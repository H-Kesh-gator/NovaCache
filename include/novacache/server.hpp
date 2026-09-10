#pragma once
// server.hpp — the glue layer. Owns the listening socket, one
// Connection per client (non-blocking fd + incremental RESP parser +
// outbound byte buffer), and the periodic maintenance timers (AOF
// fsync, active expiry). Nothing here does its own I/O synchronously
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
    int port = 6390;
    size_t max_keys = 100000;
    std::string aof_path = "./data/novacache.aof";
    int64_t aof_flush_interval_ms = 200;      // fsync interval — bounds data loss on power failure
                                                // (a mere process crash loses nothing; see aof.hpp)
    int64_t active_expire_interval_ms = 100;  // how often to sweep for expired keys
};

class Server {
public:
    explicit Server(ServerConfig cfg);
    void run(); // blocks forever

private:
    struct Connection {
        int fd;
        RespParser parser;
        std::string write_buf;
    };

    ServerConfig cfg_;
    EventLoop loop_;
    Store store_;
    PubSub pubsub_;
    Aof aof_;
    std::unordered_map<int, Connection> conns_;

    void replay_aof();
    void on_accept(int listen_fd);
    void on_readable(int fd);
    void on_writable(int fd);
    void queue_write(int fd, const std::string& bytes);
    void close_conn(int fd);
};

} // namespace nc
