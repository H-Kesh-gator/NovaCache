#pragma once
// store.hpp — the actual data engine. Runs entirely on the event
// loop's single thread (see event_loop.hpp), which is why there is
// NOT ONE mutex anywhere in this class — every command handler runs
// to completion before the next one starts, so there's no concurrent
// access to guard against. That's a real, load-bearing consequence
// of the single-threaded reactor architecture, not an oversight.
//
// Two independent expiry paths, matching how Redis actually does it:
//   - LAZY: checked on every access (find_live) — a read/write to an
//     expired key deletes it on the spot and behaves as if missing.
//   - ACTIVE: a periodic timer (active_expire_cycle, wired up in
//     server.cpp) samples a handful of keys with a TTL and deletes
//     any that have expired, so memory used by keys nobody ever
//     touches again still gets reclaimed.
//
// LFU by key count: buckets are ordered by frequency, and each bucket
// keeps its keys in access order. The oldest key in the first bucket
// is the victim. Promotion only needs the immediately adjacent bucket.

#include <string>
#include <vector>
#include <deque>
#include <unordered_map>
#include <list>
#include <optional>
#include <cstdint>
#include "value.hpp"

namespace nc {

class Store {
public:
    explicit Store(size_t max_keys = 100000);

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

    // --- maintenance (called by server.cpp's periodic timer) ---
    size_t active_expire_cycle(int max_samples = 20);
    size_t key_count() const { return map_.size(); }

private:
    struct FrequencyBucket {
        uint64_t count;
        std::list<std::string> keys; // newest first
    };

    struct Entry {
        ValueType type = ValueType::STRING;
        std::string str;
        std::deque<std::string> list;
        std::unordered_map<std::string, std::string> hash;
        std::optional<int64_t> expire_at_ms;
        std::list<FrequencyBucket>::iterator bucket;
        std::list<std::string>::iterator position;
    };

    std::unordered_map<std::string, Entry> map_;
    std::list<FrequencyBucket> frequencies_;
    size_t max_keys_;

    // Returns the live entry for `key`, lazily deleting (and
    // returning nullptr for) one that's expired. Increments frequency
    // on every successful lookup.
    Entry* find_live(const std::string& key);
    // Returns the entry for `key`, creating a fresh one of `type` if
    // absent. Throws WrongTypeError if it exists as a different type.
    Entry& get_or_create(const std::string& key, ValueType type);
    void touch(Entry& entry);
    Entry& insert_new(const std::string& key, ValueType type);
    void erase_key(const std::string& key);
};

} // namespace nc
