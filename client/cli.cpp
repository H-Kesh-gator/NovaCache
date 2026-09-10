// cli.cpp — a small RESP client. Reuses novacache/resp.hpp's encoding
// helpers for requests (the same functions the server uses to encode
// replies work fine for encoding this client's requests — RESP's
// request and reply framing share the same primitive types). Reply
// PARSING is client-specific (turning bytes into something printable
// rather than into Store calls), so that part is local to this file.
//
// Usage:
//   novacache_cli <host> <port> <command> [args...]   (one-shot)
//   novacache_cli <host> <port>                        (interactive)

#include "novacache/resp.hpp"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <stdexcept>

namespace {

int connect_to(const std::string& host, int port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) throw std::runtime_error("socket() failed");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        throw std::runtime_error("invalid host '" + host + "' (expects a dotted IP, e.g. 127.0.0.1)");
    }
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        throw std::runtime_error("could not connect to " + host + ":" + std::to_string(port));
    }
    return fd;
}

// Minimal buffered reader so read_line()/read_exact() don't issue a
// syscall per byte. Not compacted across calls — fine for a
// short-lived CLI session, not something a long-running client would
// want to copy as-is.
struct BufReader {
    int fd;
    std::string buf;
    size_t pos = 0;

    std::string read_line() {
        while (true) {
            size_t idx = buf.find("\r\n", pos);
            if (idx != std::string::npos) {
                std::string line = buf.substr(pos, idx - pos);
                pos = idx + 2;
                return line;
            }
            fill();
        }
    }
    std::string read_exact(size_t n) {
        while (buf.size() - pos < n) fill();
        std::string result = buf.substr(pos, n);
        pos += n;
        return result;
    }
    void fill() {
        char tmp[4096];
        ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) throw std::runtime_error("connection closed while reading reply");
        buf.append(tmp, static_cast<size_t>(n));
    }
};

std::string format_reply(BufReader& r) {
    std::string line = r.read_line();
    if (line.empty()) return "(empty reply)";
    char type = line[0];
    std::string rest = line.substr(1);
    switch (type) {
        case '+': return rest;
        case '-': return "(error) " + rest;
        case ':': return rest;
        case '$': {
            long len = std::stol(rest);
            if (len < 0) return "(nil)";
            std::string data = r.read_exact(static_cast<size_t>(len));
            r.read_exact(2); // trailing CRLF
            return data;
        }
        case '*': {
            long count = std::stol(rest);
            if (count < 0) return "(nil)";
            if (count == 0) return "(empty array)";
            std::string out;
            for (long i = 0; i < count; i++) {
                out += std::to_string(i + 1) + ") " + format_reply(r);
                if (i + 1 < count) out += "\n";
            }
            return out;
        }
        default: return line;
    }
}

void send_command(int fd, const std::vector<std::string>& args) {
    std::string frame = nc::resp_array_header(args.size());
    for (auto& a : args) frame += nc::resp_bulk_string(a);
    size_t sent = 0;
    while (sent < frame.size()) {
        ssize_t n = ::send(fd, frame.data() + sent, frame.size() - sent, 0);
        if (n <= 0) throw std::runtime_error("connection lost while sending command");
        sent += static_cast<size_t>(n);
    }
}

std::vector<std::string> tokenize(const std::string& line) {
    std::istringstream iss(line);
    std::vector<std::string> args;
    std::string tok;
    while (iss >> tok) args.push_back(tok);
    return args;
}

} // namespace

int main(int argc, char** argv) {
    std::cout << std::unitbuf; // flush after every write — critical for the
                                // SUBSCRIBE loop, where messages arrive
                                // asynchronously and a piped/redirected
                                // stdout is otherwise fully buffered
    if (argc < 3) {
        std::cerr << "usage: " << argv[0] << " <host> <port> [command args...]\n";
        return 1;
    }
    std::string host = argv[1];
    int port = std::stoi(argv[2]);

    try {
        int fd = connect_to(host, port);
        BufReader reader{fd, "", 0};

        if (argc > 3) {
            std::vector<std::string> args(argv + 3, argv + argc);
            send_command(fd, args);
            std::cout << format_reply(reader) << "\n";
            std::string upper0 = args[0];
            for (auto& c : upper0) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (upper0 == "SUBSCRIBE") {
                // Matches real redis-cli: a one-shot SUBSCRIBE doesn't
                // exit after the confirmation — it blocks, printing
                // every pushed message, until the connection closes
                // or the process is killed.
                while (true) std::cout << format_reply(reader) << "\n";
            }
            ::close(fd);
            return 0;
        }

        std::cout << "NovaCache CLI. Type commands (e.g. SET foo bar), or 'quit'.\n";
        std::string line;
        while (true) {
            std::cout << host << ":" << port << "> " << std::flush;
            if (!std::getline(std::cin, line)) break;
            auto args = tokenize(line);
            if (args.empty()) continue;
            std::string upper0 = args[0];
            for (auto& c : upper0) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (upper0 == "QUIT" || upper0 == "EXIT") break;

            send_command(fd, args);
            std::cout << format_reply(reader) << "\n";

            if (upper0 == "SUBSCRIBE") {
                std::cout << "(subscribed — printing pushed messages; Ctrl+C to stop)\n";
                while (true) std::cout << format_reply(reader) << "\n";
            }
        }
        ::close(fd);
    } catch (const std::exception& ex) {
        std::cerr << "error: " << ex.what() << "\n";
        return 1;
    }
    return 0;
}
