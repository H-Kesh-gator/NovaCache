#pragma once
// util.hpp — tiny shared helpers: logging and monotonic time. Kept
// deliberately small; unlike QuorumKV this project has no wire-level
// binary encoding to share here (RESP is text-ish and lives in
// resp.hpp), so there's less for a "util" module to do.

#include <chrono>
#include <cstdio>
#include <string>

namespace nc {

inline long long now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

inline long long wall_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

enum class LogLevel { DEBUG, INFO, WARN, ERROR };

inline void log(LogLevel lvl, const std::string& msg) {
    const char* tag = lvl == LogLevel::DEBUG ? "DEBUG" : lvl == LogLevel::INFO ? "INFO " :
                       lvl == LogLevel::WARN ? "WARN " : "ERROR";
    std::fprintf(stderr, "[t+%lldms][%s] %s\n", now_ms(), tag, msg.c_str());
}

#define NC_LOG(lvl, msg) ::nc::log(lvl, (msg))

} // namespace nc
