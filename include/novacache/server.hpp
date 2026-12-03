#pragma once
// server.hpp — the glue layer. Owns the listening socket, one
// Connection per client (non-blocking fd + incremental RESP parser +
// outbound byte buffer), and the periodic maintenance timers (AOF
// fsync). Nothing here does its own I/O synchronously
// past a single non-blocking syscall — everything routes through
// EventLoop's callbacks.

#include <string>
#include <unordered_map>
#include <cstdint>
#include "event_loop.hpp"
#include "resp.hpp"
#include "store.hpp"
#include "pubsub.hpp"
#include "aof.hpp"

namespace nc {

struct ServerConfig {
    std::string primary_host;
    int primary_port = 6379;
    int port = 6390;
    std::string aof_path = "./data/novacache.aof";
    int64_t aof_flush_interval_ms = 200;      // fsync interval — bounds data loss on power failure
                                                // (a mere process crash loses nothing; see aof.hpp)
};

class Server {
public:
    explicit Server(ServerConfig cfg);
    void run(); // blocks forever

private:
    struct Connection {
        int fd = -1;
        bool transaction = false;
        std::vector<std::vector<std::string>> queued;
        long long last_write = 0;
        long long wait_count = -1;
        long long deadline = 0;
        RespParser parser;
        std::string write_buf;
    };

    ServerConfig cfg_;
    EventLoop loop_;
    Store store_;
    PubSub pubsub_;
    Aof aof_;
    std::unordered_map<int, Connection> conns_;

    int upstream_ = -1;
    long long offset_ = 0;
    std::string repl_id_;
    std::unordered_map<int, long long> replicas_;
    void connect_primary();
    void drain_commands(int fd);
    void handle(int fd, const std::vector<std::string>& args, size_t wire_size);
    std::string execute(int fd, const std::vector<std::string>& args);
    void propagate(const std::string& frame);
    long long acknowledged(long long offset) const;
    void finish_waits();
    void replay_aof();
    void on_accept(int listen_fd);
    void on_readable(int fd);
    void on_writable(int fd);
    void queue_write(int fd, const std::string& bytes);
    void close_conn(int fd);
};

} // namespace nc
