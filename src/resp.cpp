#include "novacache/resp.hpp"

namespace nc {

std::optional<std::string> RespParser::try_read_line(size_t& cursor) const {
    size_t idx = buf_.find("\r\n", cursor);
    if (idx == std::string::npos) return std::nullopt;
    std::string line = buf_.substr(cursor, idx - cursor);
    cursor = idx + 2;
    return line;
}

bool RespParser::try_parse_command(std::vector<std::string>& out) {
    out.clear();
    size_t cursor = 0;

    auto header = try_read_line(cursor);
    if (!header) return false; // need more bytes
    if (header->empty() || (*header)[0] != '*') {
        error_ = true;
        error_msg_ = "expected array ('*') header, got: " + (header->empty() ? "<empty>" : *header);
        return false;
    }

    long count;
    try {
        count = std::stol(header->substr(1));
    } catch (...) {
        error_ = true;
        error_msg_ = "malformed array length";
        return false;
    }
    if (count <= 0) {
        // Empty/null command array — a well-formed no-op. Consume it
        // and hand back an empty vector; the caller just skips it.
        buf_.erase(0, cursor);
        return true;
    }

    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(count));
    for (long i = 0; i < count; i++) {
        auto bulk_header = try_read_line(cursor);
        if (!bulk_header) return false; // partial command — buffer left untouched
        if (bulk_header->empty() || (*bulk_header)[0] != '$') {
            error_ = true;
            error_msg_ = "expected bulk string ('$') header";
            return false;
        }
        long blen;
        try {
            blen = std::stol(bulk_header->substr(1));
        } catch (...) {
            error_ = true;
            error_msg_ = "malformed bulk string length";
            return false;
        }
        if (blen < 0) { args.push_back(""); continue; } // null bulk — treat as empty arg

        size_t need = cursor + static_cast<size_t>(blen) + 2; // + trailing \r\n
        if (need > buf_.size()) return false; // partial — wait for more bytes

        args.push_back(buf_.substr(cursor, static_cast<size_t>(blen)));
        cursor += static_cast<size_t>(blen);
        if (buf_[cursor] != '\r' || buf_[cursor + 1] != '\n') {
            error_ = true;
            error_msg_ = "bulk string missing CRLF terminator";
            return false;
        }
        cursor += 2;
    }

    buf_.erase(0, cursor); // commit — only now that the WHOLE command is present
    out = std::move(args);
    return true;
}

} // namespace nc
