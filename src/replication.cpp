#include "novacache/server.hpp"
#include "novacache/commands.hpp"
#include "novacache/util.hpp"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <climits>
#include <fcntl.h>
#include <netdb.h>
#include <sstream>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace nc {
namespace {
using Args = std::vector<std::string>;
std::string uppercase(std::string value) {
    for (char& c : value) c = std::toupper(static_cast<unsigned char>(c));
    return value;
}
bool number(const std::string& text, long long& out) {
    auto result = std::from_chars(text.data(), text.data() + text.size(), out);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size() && out >= 0;
}
std::string read_exact(int fd, size_t size) {
    std::string bytes(size, '\0');
    for (size_t pos = 0; pos < size;) {
        auto n = recv(fd, bytes.data() + pos, size - pos, 0);
        if (n <= 0) throw std::runtime_error("primary handshake interrupted");
        pos += n;
    }
    return bytes;
}
std::string read_line(int fd) {
    std::string line;
    while (line.size() < 1024) {
        line += read_exact(fd, 1);
        if (line.size() >= 2 && line.compare(line.size()-2, 2, "\r\n") == 0)
            return line.substr(0, line.size()-2);
    }
    throw std::runtime_error("invalid primary response");
}
void send_frame(int fd, const Args& args) {
    auto frame = resp_bulk_array(args);
    for (size_t pos = 0; pos < frame.size();) {
        auto n = send(fd, frame.data()+pos, frame.size()-pos, MSG_NOSIGNAL);
        if (n <= 0) throw std::runtime_error("primary handshake write failed");
        pos += n;
    }
}
// Empty Redis database: version header, EOF opcode and disabled-checksum trailer.
const std::string empty_rdb = std::string("REDIS0011") + char(0xff) + std::string(8, '\0');
}

void Server::connect_primary() {
    addrinfo hints{}, *addresses = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(cfg_.primary_host.c_str(), std::to_string(cfg_.primary_port).c_str(), &hints, &addresses))
        throw std::runtime_error("cannot resolve primary");
    for (auto* addr = addresses; addr; addr = addr->ai_next) {
        int fd = socket(addr->ai_family, SOCK_STREAM, 0);
        if (fd < 0) continue;
        timeval timeout{5, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        if (connect(fd, addr->ai_addr, addr->ai_addrlen) == 0) { upstream_ = fd; break; }
        close(fd);
    }
    freeaddrinfo(addresses);
    if (upstream_ < 0) throw std::runtime_error("cannot connect to primary");
    for (const Args& args : std::vector<Args>{{"PING"},{"REPLCONF","listening-port",std::to_string(cfg_.port)},{"REPLCONF","capa","psync2"}}) {
        send_frame(upstream_, args);
        if (read_line(upstream_) != (args[0] == "PING" ? "+PONG" : "+OK"))
            throw std::runtime_error("primary rejected handshake");
    }
    send_frame(upstream_, {"PSYNC","?","-1"});
    std::istringstream header(read_line(upstream_));
    std::string status;
    if (!(header >> status >> repl_id_ >> offset_) || status != "+FULLRESYNC" || offset_ < 0)
        throw std::runtime_error("expected FULLRESYNC");
    auto length = read_line(upstream_);
    long long size = 0;
    if (length.empty() || length[0] != '$' || !number(length.substr(1),size) ||
        size != static_cast<long long>(empty_rdb.size()) || read_exact(upstream_,size) != empty_rdb)
        throw std::runtime_error("unsupported replication snapshot");
    fcntl(upstream_, F_SETFL, fcntl(upstream_, F_GETFL) | O_NONBLOCK);
    int fd = upstream_;
    conns_.try_emplace(fd).first->second.fd = fd;
    loop_.add_fd(fd,[this,fd]{ on_readable(fd); },[this,fd]{ on_writable(fd); });
}

void Server::drain_commands(int fd) {
    while (conns_.count(fd)) {
        auto& client = conns_.at(fd);
        if (client.wait_count >= 0) return;
        Args args;
        auto before = client.parser.buffered_bytes();
        if (!client.parser.try_parse_command(args)) {
            if (client.parser.has_error()) close_conn(fd);
            return;
        }
        if (!args.empty()) handle(fd,args,before-client.parser.buffered_bytes());
    }
}

void Server::propagate(const std::string& frame) {
    offset_ += frame.size();
    std::vector<int> targets;
    for (auto [fd, ack] : replicas_) targets.push_back(fd);
    for (int fd : targets) queue_write(fd,frame);
}

std::string Server::execute(int fd, const Args& args) {
    const bool write = is_write_command(uppercase(args[0]));
    if (write && !cfg_.primary_host.empty() && fd != upstream_)
        return resp_error_raw("READONLY replica accepts writes only from its primary");
    bool close = false;
    CommandContext ctx{store_,pubsub_,fd,[this](int target,const std::string& bytes){ queue_write(target,bytes); }};
    auto reply = dispatch_command(args,ctx,close);
    if (write && !reply.empty() && reply.front() != '-' && cfg_.primary_host.empty()) {
        Args record = args;
        const auto name = uppercase(args[0]);
        if ((name == "SET" && args.size() == 5) || name == "EXPIRE") {
            auto remaining = store_.ttl_ms(args[1]);
            if (!remaining) record = {"DEL", args[1]};
            else {
                auto deadline = std::to_string(wall_ms() + *remaining);
                if (name == "SET") record = {"SET", args[1], args[2], "PXAT", deadline};
                else record = {"PEXPIREAT", args[1], deadline};
            }
        }
        aof_.append_command(record);
        propagate(resp_bulk_array(record));
        if (conns_.count(fd)) conns_.at(fd).last_write = offset_;
    }
    return reply;
}

long long Server::acknowledged(long long target) const {
    return std::count_if(replicas_.begin(),replicas_.end(),[target](auto& peer){ return peer.second >= target; });
}

void Server::finish_waits() {
    std::vector<int> ready;
    for (const auto& [fd,c] : conns_)
        if (c.wait_count >= 0 && (acknowledged(c.last_write) >= c.wait_count ||
            (c.deadline && now_ms() >= c.deadline))) ready.push_back(fd);
    for (int fd : ready) {
        if (!conns_.count(fd)) continue;
        auto& c = conns_.at(fd);
        c.wait_count = -1;
        queue_write(fd,resp_integer(acknowledged(c.last_write)));
        drain_commands(fd);
    }
}

void Server::handle(int fd,const Args& a,size_t bytes) {
    auto& c = conns_.at(fd);
    auto cmd = uppercase(a[0]);
    auto reply = [&](const std::string& value){ queue_write(fd,value); };
    if (fd == upstream_) {
        if (cmd == "REPLCONF" && a.size()==3 && uppercase(a[1])=="GETACK")
            reply(resp_bulk_array({"REPLCONF","ACK",std::to_string(offset_)}));
        else execute(fd,a);
        offset_ += bytes;
        return;
    }
    if (cmd=="MULTI" || cmd=="EXEC" || cmd=="DISCARD") {
        if (a.size()!=1) return reply(resp_error("wrong transaction command arity"));
        if (cmd=="MULTI") {
            if (c.transaction) return reply(resp_error("MULTI calls cannot be nested"));
            c.transaction=true;
            return reply("+OK\r\n");
        }
        if (!c.transaction) return reply(resp_error(cmd+" without MULTI"));
        c.transaction=false;
        auto commands=std::move(c.queued);
        c.queued.clear();
        if (cmd=="DISCARD") return reply("+OK\r\n");
        auto result=resp_array_header(commands.size());
        for (const auto& command:commands) result+=execute(fd,command);
        return reply(result);
    }
    if (c.transaction) {
        c.queued.push_back(a);
        return reply("+QUEUED\r\n");
    }
    if (cmd=="INFO" && (a.size()==1 || (a.size()==2 && uppercase(a[1])=="REPLICATION")))
        return reply(resp_bulk_string("role:"+std::string(cfg_.primary_host.empty()?"master":"slave")+
          "\r\nmaster_replid:"+repl_id_+"\r\nmaster_repl_offset:"+std::to_string(offset_)+"\r\n"));
    if (cmd=="REPLCONF" && a.size()==3) {
        auto option=uppercase(a[1]);
        long long ack;
        if (option=="ACK" && replicas_.count(fd) && number(a[2],ack)) {
            replicas_[fd]=std::max(replicas_[fd],std::min(ack,offset_));
            return;
        }
        if (option=="LISTENING-PORT" || option=="CAPA") return reply("+OK\r\n");
        return reply(resp_error("invalid REPLCONF"));
    }
    if (cmd=="PSYNC" && a.size()==3 && a[1]=="?" && a[2]=="-1" && cfg_.primary_host.empty()) {
        replicas_[fd]=0;
        return reply("+FULLRESYNC "+repl_id_+" "+std::to_string(offset_)+"\r\n$"+
                     std::to_string(empty_rdb.size())+"\r\n"+empty_rdb);
    }
    if (cmd=="WAIT") {
        long long required, timeout;
        if (a.size()!=3 || !number(a[1],required) || !number(a[2],timeout) || timeout>LLONG_MAX-now_ms())
            return reply(resp_error("expected WAIT replica-count timeout-ms"));
        auto count=acknowledged(c.last_write);
        if (count>=required) return reply(resp_integer(count));
        c.wait_count=required;
        c.deadline=timeout ? now_ms()+timeout : 0;
        propagate(resp_bulk_array({"REPLCONF","GETACK","*"}));
        return;
    }
    reply(execute(fd,a));
    if (cmd=="QUIT" && conns_.count(fd)) close_conn(fd);
}
} // namespace nc
