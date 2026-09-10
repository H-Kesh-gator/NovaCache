#pragma once
// value.hpp — every key holds a Value of exactly one type: STRING,
// LIST, or HASH (Redis's real type set is bigger — sets, sorted
// sets, streams — trimmed here to keep scope reasonable while still
// showing multi-type dispatch, not just a plain string map).
//
// A plain tagged struct (one member per type, unused ones empty) is
// used instead of std::variant — a few wasted bytes per key in
// exchange for call sites that read as ordinary field access instead
// of std::visit boilerplate. Worth being upfront about if asked: a
// variant (or a union with manual lifetime management) would be the
// memory-efficient choice for a real cache holding millions of tiny
// string-only keys.

#include <string>
#include <deque>
#include <unordered_map>
#include <stdexcept>

namespace nc {

enum class ValueType { STRING, LIST, HASH };

inline const char* type_name(ValueType t) {
    switch (t) {
        case ValueType::STRING: return "string";
        case ValueType::LIST: return "list";
        case ValueType::HASH: return "hash";
    }
    return "?";
}

// Thrown when a command targets a key that exists but holds the
// wrong type (e.g. LPUSH on a key created by SET) — mirrors Redis's
// real "WRONGTYPE" error family.
struct WrongTypeError : std::runtime_error {
    explicit WrongTypeError(ValueType actual)
        : std::runtime_error(std::string("WRONGTYPE Operation against a key holding the wrong "
                                          "kind of value (is a ") + type_name(actual) + ")") {}
};

} // namespace nc
