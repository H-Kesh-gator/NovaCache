#pragma once
// store.hpp — the actual data engine. Runs entirely on the event
// loop's single thread (see event_loop.hpp), which is why there is
// NOT ONE mutex anywhere in this class — every command handler runs
// to completion before the next one starts, so there's no concurrent
// access to guard against. That's a real, load-bearing consequence
// of the single-threaded reactor architecture, not an oversight.
//
// Keys expire on access. Inserting a new key does not displace live keys.

#include <string>
#include <vector>
#include <deque>
#include <unordered_map>
#include <optional>
#include <cstdint>
#include "value.hpp"

namespace nc {

class Store {
public:

    // --- string ---
    void set(const std::string& key, const std::string& val,
             std::optional<int64_t> expire_at_ms = std::nullopt);
    std::optional<std::string> get(const std::string& key);
    long long incr_by(const std::string& key, long long delta); // throws std::invalid_argument if not integer-valued

    // --- generic (any type) ---
    bool del(const std::string& key);
    bool exists(const std::string& key);
    bool expire(const std::string& key, int64_t ttl_ms); // sets/overwrites TTL on an existing key
    std::optional<int64_t> ttl_ms(const std::string& key); // remaining ms; -1 = no TTL; nullopt = missing/expired
    ValueType type_of(const std::string& key); // throws std::out_of_range if missing

    // --- list ---
    long long lpush(const std::string& key, const std::vector<std::string>& vals);
    long long rpush(const std::string& key, const std::vector<std::string>& vals);
    std::optional<std::string> lpop(const std::string& key);
    std::optional<std::string> rpop(const std::string& key);
    std::vector<std::string> lrange(const std::string& key, long start, long stop);
    long long llen(const std::string& key);

    // --- hash ---
    long long hset(const std::string& key, const std::string& field, const std::string& val); // 1 = new field, 0 = updated
    std::optional<std::string> hget(const std::string& key, const std::string& field);
    long long hdel(const std::string& key, const std::string& field);
    std::vector<std::pair<std::string, std::string>> hgetall(const std::string& key);

    size_t key_count() const { return map_.size(); }

private:
    struct Entry {
        ValueType type = ValueType::STRING;
        std::string str;
        std::deque<std::string> list;
        std::unordered_map<std::string, std::string> hash;
        std::optional<int64_t> expire_at_ms;
    };

    std::unordered_map<std::string, Entry> map_;

    // Returns the live entry for `key`, lazily deleting (and
    // returning nullptr for) one that's expired.
    Entry* find_live(const std::string& key);
    // Returns the entry for `key`, creating a fresh one of `type` if
    // absent. Throws WrongTypeError if it exists as a different type.
    Entry& get_or_create(const std::string& key, ValueType type);
    void erase_key(const std::string& key);
};

} // namespace nc
