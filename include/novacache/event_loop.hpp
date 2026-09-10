#pragma once
// event_loop.hpp — a minimal single-threaded reactor built on Linux
// epoll. This is the core architectural difference from QuorumKV: that
// project ran one blocking OS thread per connection (recv() just sits
// there until data arrives); this one runs ONE thread total, and
// epoll_wait() tells it which of potentially thousands of sockets are
// actually ready to read/write right now. It's the same model Redis,
// Nginx, and Node.js's libuv use for exactly the reason it's used
// here: a thread per connection burns a stack (typically ~8MB
// reserved, even if unused) and a context switch per connection,
// neither of which scales to tens of thousands of concurrent clients
// the way one thread polling many fds does.
//
// The trade-off, worth being able to state plainly: a single event
// loop thread means one slow callback (a huge command, a blocking
// syscall inside a handler) stalls every other connection. Real
// Redis is also fundamentally single-threaded for this reason (its
// concurrency comes from being fast per-op, not from parallelism) —
// this project follows that same model rather than a thread pool.

#include <functional>
#include <unordered_map>
#include <vector>
#include <cstdint>

namespace nc {

class EventLoop {
public:
    using IOCallback = std::function<void()>;
    using TimerCallback = std::function<void()>;

    EventLoop();
    ~EventLoop();

    // Registers fd for readiness callbacks. Either callback may be
    // empty (e.g. a listening socket only ever needs on_readable).
    void add_fd(int fd, IOCallback on_readable, IOCallback on_writable);
    // Changes which events are being watched for (e.g. a connection
    // enables EPOLLOUT once it has buffered bytes to flush, and
    // disables it again once the write buffer drains — watching for
    // "writable" when there's nothing to write would just spin).
    void set_interest(int fd, bool want_read, bool want_write);
    void remove_fd(int fd);

    // Invokes cb every interval_ms for as long as the loop runs.
    void add_periodic_timer(int64_t interval_ms, TimerCallback cb);

    void run();
    void stop();

private:
    struct FdHandlers {
        IOCallback on_readable;
        IOCallback on_writable;
    };
    struct Timer {
        int64_t interval_ms;
        int64_t next_fire_ms;
        TimerCallback cb;
    };

    int epfd_;
    bool running_ = true;
    std::unordered_map<int, FdHandlers> handlers_;
    std::vector<Timer> timers_;

    int next_timeout_ms() const;
    void fire_due_timers();
};

} // namespace nc
