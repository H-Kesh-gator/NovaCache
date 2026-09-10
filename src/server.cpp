#include "novacache/server.hpp"
#include "novacache/commands.hpp"
#include "novacache/util.hpp"
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include <cerrno>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <sstream>

namespace nc {

namespace {
std::string upper(const std::string& s) {
    std::string r = s;
    std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return std::toupper(c); });
    return r;
}

int make_listen_socket(int port) {
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) throw std::runtime_error("socket() failed");
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        throw std::runtime_error("bind() failed on port " + std::to_string(port));
    }
    if (::listen(fd, 128) < 0) throw std::runtime_error("listen() failed");
    return fd;
}
} // namespace

Server::Server(ServerConfig cfg)
    : cfg_(std::move(cfg)), store_(cfg_.max_keys), aof_(cfg_.aof_path) {}

void Server::replay_aof() {
    CommandContext replay_ctx{store_, pubsub_, -1, [](int, const std::string&) {}};
    size_t n = aof_.replay([&](const std::vector<std::string>& args) {
        bool close = false;
        dispatch_command(args, replay_ctx, close); // side effects on store_ only — never re-appended to the AOF
    });
    NC_LOG(LogLevel::INFO, "replayed " + std::to_string(n) + " command(s) from AOF, " +
                            std::to_string(store_.key_count()) + " key(s) restored");
}

void Server::run() {
    replay_aof();

    int listen_fd = make_listen_socket(cfg_.port);
    loop_.add_fd(listen_fd, [this, listen_fd] { on_accept(listen_fd); }, nullptr);

    loop_.add_periodic_timer(cfg_.active_expire_interval_ms, [this] {
        store_.active_expire_cycle(20);
    });
    loop_.add_periodic_timer(cfg_.aof_flush_interval_ms, [this] {
        aof_.flush();
    });

    NC_LOG(LogLevel::INFO, "NovaCache listening on :" + std::to_string(cfg_.port) +
                            " (max_keys=" + std::to_string(cfg_.max_keys) +
                            ", aof=" + cfg_.aof_path + ")");
    loop_.run();
}

void Server::on_accept(int listen_fd) {
    while (true) {
        int fd = ::accept4(listen_fd, nullptr, nullptr, SOCK_NONBLOCK);
        if (fd < 0) break; // EAGAIN — no more pending connections right now
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        conns_.emplace(fd, Connection{fd, RespParser{}, std::string{}});
        loop_.add_fd(fd, [this, fd] { on_readable(fd); }, [this, fd] { on_writable(fd); });
    }
}

void Server::on_readable(int fd) {
    char buf[65536];
    while (true) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n == 0) { close_conn(fd); return; }               // peer closed
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break; // drained for now
            close_conn(fd);
            return;
        }

        auto it = conns_.find(fd);
        if (it == conns_.end()) return; // shouldn't happen, but never touch a freed connection
        Connection& conn = it->second;
        conn.parser.feed(buf, static_cast<size_t>(n));

        while (true) {
            std::vector<std::string> args;
            if (!conn.parser.try_parse_command(args)) {
                if (conn.parser.has_error()) {
                    queue_write(fd, resp_error("Protocol error: " + conn.parser.error_message()));
                    close_conn(fd);
                    return;
                }
                break; // incomplete command — wait for more bytes
            }
            if (args.empty()) continue; // a well-formed no-op array

            bool should_close = false;
            CommandContext ctx{store_, pubsub_, fd, [this](int f, const std::string& b) { queue_write(f, b); }};
            std::string reply = dispatch_command(args, ctx, should_close);
            queue_write(fd, reply);

            std::string cmd = upper(args[0]);
            if (is_write_command(cmd)) aof_.append_command(args);

            if (should_close) { close_conn(fd); return; }
        }

        if (static_cast<size_t>(n) < sizeof(buf)) break; // short read — socket is drained for now
    }
}

void Server::on_writable(int fd) {
    auto it = conns_.find(fd);
    if (it == conns_.end()) return;
    Connection& conn = it->second;
    if (conn.write_buf.empty()) { loop_.set_interest(fd, true, false); return; }

    ssize_t n = ::send(fd, conn.write_buf.data(), conn.write_buf.size(), 0);
    if (n > 0) conn.write_buf.erase(0, static_cast<size_t>(n));
    else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) { close_conn(fd); return; }

    loop_.set_interest(fd, true, !conn.write_buf.empty());
}

void Server::queue_write(int fd, const std::string& bytes) {
    if (bytes.empty()) return;
    auto it = conns_.find(fd);
    if (it == conns_.end()) return; // e.g. a pub/sub fan-out target that already disconnected
    Connection& conn = it->second;

    bool was_empty = conn.write_buf.empty();
    conn.write_buf += bytes;

    if (was_empty) {
        // Opportunistic immediate send: most replies are small enough
        // to leave straight away, so this avoids paying a whole extra
        // epoll round-trip for the common case.
        ssize_t n = ::send(fd, conn.write_buf.data(), conn.write_buf.size(), 0);
        if (n > 0) conn.write_buf.erase(0, static_cast<size_t>(n));
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) { close_conn(fd); return; }
    }
    if (!conn.write_buf.empty()) loop_.set_interest(fd, true, true); // register for EPOLLOUT until drained
}

void Server::close_conn(int fd) {
    pubsub_.unsubscribe_all(fd);
    loop_.remove_fd(fd);
    ::close(fd);
    conns_.erase(fd);
}

} // namespace nc
