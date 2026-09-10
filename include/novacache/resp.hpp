#pragma once
// resp.hpp — the Redis Serialization Protocol. Implementing the real
// protocol (not an invented one) means `redis-cli -p <port>` can
// talk to this server, which is a nice, verifiable claim to make.
//
// Requests always arrive as an RESP "array of bulk strings" (Redis
// calls this the multibulk format) — e.g. `SET foo bar` on the wire is:
//
//   *3\r\n$3\r\nSET\r\n$3\r\nfoo\r\n$3\r\nbar\r\n
//   ^^^^ 3 elements       ^^^^ 3-byte bulk "SET"   (then "foo", "bar" the same way)
//
// Responses use whichever of RESP's five reply types fits:
//   +OK\r\n                simple string
//   -ERR wrong # args\r\n  error
//   :1000\r\n               integer
//   $6\r\nfoobar\r\n         bulk string        ($-1\r\n = null)
//   *2\r\n...\r\n...\r\n      array of the above (*-1\r\n = null array)
//
// RespParser is INCREMENTAL because of how the event loop works: a
// non-blocking recv() can return any number of bytes, including a
// command split across two, three, or a hundred reads. feed() just
// appends whatever arrived; try_parse_command() attempts a full
// parse and only consumes bytes from the buffer once a complete
// command is actually available, so a half-arrived command safely
// waits for the next feed() without corrupting state.

#include <string>
#include <vector>
#include <optional>
#include <cstdint>

namespace nc {

class RespParser {
public:
    void feed(const char* data, size_t len) { buf_.append(data, len); }
    size_t buffered_bytes() const { return buf_.size(); }

    // Tries to parse one full command from the front of the buffer.
    // Returns true + fills `out` (and consumes those bytes) on
    // success. Returns false with the buffer untouched if more bytes
    // are needed. On a genuine protocol violation, sets has_error().
    bool try_parse_command(std::vector<std::string>& out);

    bool has_error() const { return error_; }
    const std::string& error_message() const { return error_msg_; }

private:
    std::string buf_;
    bool error_ = false;
    std::string error_msg_;

    std::optional<std::string> try_read_line(size_t& cursor) const;
};

// --- response encoding (free functions — no state to carry) ---
inline std::string resp_simple_string(const std::string& s) { return "+" + s + "\r\n"; }
inline std::string resp_error(const std::string& msg) { return "-ERR " + msg + "\r\n"; }
// For errors that already carry their own code (e.g. WrongTypeError's
// "WRONGTYPE ..." message) — resp_error() would double up an "ERR" prefix.
inline std::string resp_error_raw(const std::string& msg_with_code) { return "-" + msg_with_code + "\r\n"; }
inline std::string resp_integer(long long v) { return ":" + std::to_string(v) + "\r\n"; }
inline std::string resp_bulk_string(const std::string& s) {
    return "$" + std::to_string(s.size()) + "\r\n" + s + "\r\n";
}
inline std::string resp_null_bulk() { return "$-1\r\n"; }
inline std::string resp_null_array() { return "*-1\r\n"; }
inline std::string resp_array_header(size_t n) { return "*" + std::to_string(n) + "\r\n"; }
// Convenience for an array of bulk strings (e.g. LRANGE / HGETALL results).
inline std::string resp_bulk_array(const std::vector<std::string>& items) {
    std::string out = resp_array_header(items.size());
    for (auto& s : items) out += resp_bulk_string(s);
    return out;
}

} // namespace nc
