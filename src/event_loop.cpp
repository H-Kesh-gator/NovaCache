#include "novacache/event_loop.hpp"
#include "novacache/util.hpp"
#include <sys/epoll.h>
#include <unistd.h>
#include <stdexcept>
#include <algorithm>

namespace nc {

namespace {
constexpr int kMaxEvents = 256;
}

EventLoop::EventLoop() {
    epfd_ = epoll_create1(0);
    if (epfd_ < 0) throw std::runtime_error("EventLoop: epoll_create1 failed");
}

EventLoop::~EventLoop() {
    ::close(epfd_);
}

void EventLoop::add_fd(int fd, IOCallback on_readable, IOCallback on_writable) {
    handlers_[fd] = FdHandlers{std::move(on_readable), std::move(on_writable)};
    epoll_event ev{};
    ev.events = EPOLLIN; // start read-only; writers opt in via set_interest
    ev.data.fd = fd;
    if (epoll_ctl(epfd_, EPOLL_CTL_ADD, fd, &ev) < 0) {
        throw std::runtime_error("EventLoop: epoll_ctl ADD failed");
    }
}

void EventLoop::set_interest(int fd, bool want_read, bool want_write) {
    epoll_event ev{};
    ev.events = (want_read ? static_cast<uint32_t>(EPOLLIN) : 0u) |
                (want_write ? static_cast<uint32_t>(EPOLLOUT) : 0u);
    ev.data.fd = fd;
    epoll_ctl(epfd_, EPOLL_CTL_MOD, fd, &ev);
}

void EventLoop::remove_fd(int fd) {
    epoll_ctl(epfd_, EPOLL_CTL_DEL, fd, nullptr);
    handlers_.erase(fd);
}

void EventLoop::add_periodic_timer(int64_t interval_ms, TimerCallback cb) {
    timers_.push_back(Timer{interval_ms, now_ms() + interval_ms, std::move(cb)});
}

int EventLoop::next_timeout_ms() const {
    if (timers_.empty()) return -1; // block until an fd is ready
    int64_t nearest = timers_[0].next_fire_ms;
    for (auto& t : timers_) nearest = std::min(nearest, t.next_fire_ms);
    int64_t delta = nearest - now_ms();
    return static_cast<int>(delta > 0 ? delta : 0);
}

void EventLoop::fire_due_timers() {
    int64_t t = now_ms();
    for (auto& timer : timers_) {
        if (t >= timer.next_fire_ms) {
            timer.cb();
            timer.next_fire_ms = t + timer.interval_ms;
        }
    }
}

void EventLoop::run() {
    std::vector<epoll_event> events(kMaxEvents);
    while (running_) {
        int n = epoll_wait(epfd_, events.data(), kMaxEvents, next_timeout_ms());
        if (n < 0) continue; // interrupted by a signal — just loop again
        for (int i = 0; i < n; i++) {
            int fd = events[i].data.fd;
            auto it = handlers_.find(fd);
            if (it == handlers_.end()) continue; // fd was removed by an earlier callback this batch

            uint32_t flags = events[i].events;
            // EPOLLHUP/EPOLLERR are folded into "readable": the read
            // handler's recv() will return 0/-1 and do the actual
            // connection teardown, so there's exactly one place
            // (connection.cpp) that owns close-on-error logic.
            if ((flags & (EPOLLIN | EPOLLHUP | EPOLLERR)) && it->second.on_readable) {
                it->second.on_readable();
            }
            // The callback above may have removed fd (e.g. the peer
            // disconnected) — re-check before touching it again.
            it = handlers_.find(fd);
            if (it == handlers_.end()) continue;
            if ((flags & EPOLLOUT) && it->second.on_writable) {
                it->second.on_writable();
            }
        }
        fire_due_timers();
    }
}

void EventLoop::stop() { running_ = false; }

} // namespace nc
