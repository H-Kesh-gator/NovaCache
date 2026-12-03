#include "novacache/store.hpp"
#include "novacache/util.hpp"
#include <algorithm>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace nc {

Store::Store(size_t max_keys) : max_keys_(max_keys) {
    if (max_keys == 0) throw std::invalid_argument("max_keys must be positive");
}

// ---------------------------------------------------------------------
// internals
// ---------------------------------------------------------------------

Store::Entry* Store::find_live(const std::string& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return nullptr;
    if (it->second.expire_at_ms && *it->second.expire_at_ms <= now_ms()) {
        erase_key(key);
        return nullptr;
    }
    touch(it->second);
    return &it->second;
}

Store::Entry& Store::get_or_create(const std::string& key, ValueType type) {
    auto it = map_.find(key);
    if (it != map_.end() && it->second.expire_at_ms && *it->second.expire_at_ms <= now_ms()) {
        erase_key(key);
        it = map_.end();
    }
    if (it == map_.end()) {
        return insert_new(key, type);
    }
    if (it->second.type != type) throw WrongTypeError(it->second.type);
    touch(it->second);
    return it->second;
}

Store::Entry& Store::insert_new(const std::string& key, ValueType type) {
    if (map_.size() == max_keys_) erase_key(frequencies_.front().keys.back());
    if (frequencies_.empty() || frequencies_.front().count != 1)
        frequencies_.push_front({1, {}});

    auto bucket = frequencies_.begin();
    bucket->keys.push_front(key);
    Entry& entry = map_.try_emplace(key).first->second;
    entry.type = type;
    entry.bucket = bucket;
    entry.position = bucket->keys.begin();
    return entry;
}

void Store::touch(Entry& entry) {
    auto current = entry.bucket;
    if (current->count == std::numeric_limits<uint64_t>::max()) {
        current->keys.splice(current->keys.begin(), current->keys, entry.position);
        return;
    }
    auto next = std::next(current);
    if (next == frequencies_.end() || next->count != current->count + 1)
        next = frequencies_.insert(next, {current->count + 1, {}});
    next->keys.splice(next->keys.begin(), current->keys, entry.position);
    entry.bucket = next;
    if (current->keys.empty()) frequencies_.erase(current);
}

void Store::erase_key(const std::string& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return;
    auto bucket = it->second.bucket;
    bucket->keys.erase(it->second.position);
    if (bucket->keys.empty()) frequencies_.erase(bucket);
    map_.erase(it);
}

// ---------------------------------------------------------------------
// string
// ---------------------------------------------------------------------

void Store::set(const std::string& key, const std::string& val, std::optional<int64_t> expire_at_ms) {
    Entry* entry = find_live(key);
    if (!entry) entry = &insert_new(key, ValueType::STRING);
    entry->type = ValueType::STRING;
    entry->list.clear();
    entry->hash.clear();
    entry->str = val;
    entry->expire_at_ms = expire_at_ms;
}

std::optional<std::string> Store::get(const std::string& key) {
    Entry* e = find_live(key);
    if (!e) return std::nullopt;
    if (e->type != ValueType::STRING) throw WrongTypeError(e->type);
    return e->str;
}

long long Store::incr_by(const std::string& key, long long delta) {
    Entry* e = find_live(key);
    long long cur = 0;
    if (e) {
        if (e->type != ValueType::STRING) throw WrongTypeError(e->type);
        try {
            size_t consumed = 0;
            cur = std::stoll(e->str, &consumed);
            if (consumed != e->str.size()) throw std::invalid_argument("trailing garbage");
        } catch (...) {
            throw std::invalid_argument("value is not an integer or out of range");
        }
    }
    long long updated = cur + delta;
    if (!e) e = &insert_new(key, ValueType::STRING);
    e->str = std::to_string(updated);
    return updated;
}

// ---------------------------------------------------------------------
// generic
// ---------------------------------------------------------------------

bool Store::del(const std::string& key) {
    if (!find_live(key)) return false;
    erase_key(key);
    return true;
}

bool Store::exists(const std::string& key) { return find_live(key) != nullptr; }

bool Store::expire(const std::string& key, int64_t ttl_ms) {
    Entry* e = find_live(key);
    if (!e) return false;
    e->expire_at_ms = now_ms() + ttl_ms;
    return true;
}

std::optional<int64_t> Store::ttl_ms(const std::string& key) {
    Entry* e = find_live(key);
    if (!e) return std::nullopt;
    if (!e->expire_at_ms) return -1;
    int64_t remaining = *e->expire_at_ms - now_ms();
    return remaining > 0 ? remaining : 0;
}

ValueType Store::type_of(const std::string& key) {
    Entry* e = find_live(key);
    if (!e) throw std::out_of_range("no such key: " + key);
    return e->type;
}

// ---------------------------------------------------------------------
// list
// ---------------------------------------------------------------------

long long Store::lpush(const std::string& key, const std::vector<std::string>& vals) {
    Entry& e = get_or_create(key, ValueType::LIST);
    for (auto& v : vals) e.list.push_front(v);
    return static_cast<long long>(e.list.size());
}

long long Store::rpush(const std::string& key, const std::vector<std::string>& vals) {
    Entry& e = get_or_create(key, ValueType::LIST);
    for (auto& v : vals) e.list.push_back(v);
    return static_cast<long long>(e.list.size());
}

std::optional<std::string> Store::lpop(const std::string& key) {
    Entry* e = find_live(key);
    if (!e) return std::nullopt;
    if (e->type != ValueType::LIST) throw WrongTypeError(e->type);
    if (e->list.empty()) return std::nullopt;
    std::string v = e->list.front();
    e->list.pop_front();
    if (e->list.empty()) erase_key(key); // an emptied list key disappears, matching real Redis
    return v;
}

std::optional<std::string> Store::rpop(const std::string& key) {
    Entry* e = find_live(key);
    if (!e) return std::nullopt;
    if (e->type != ValueType::LIST) throw WrongTypeError(e->type);
    if (e->list.empty()) return std::nullopt;
    std::string v = e->list.back();
    e->list.pop_back();
    if (e->list.empty()) erase_key(key);
    return v;
}

std::vector<std::string> Store::lrange(const std::string& key, long start, long stop) {
    Entry* e = find_live(key);
    if (!e) return {};
    if (e->type != ValueType::LIST) throw WrongTypeError(e->type);
    long n = static_cast<long>(e->list.size());
    if (n == 0) return {};
    if (start < 0) start = std::max(0L, n + start);
    if (stop < 0) stop = n + stop;
    if (stop >= n) stop = n - 1;
    if (start > stop || start >= n) return {};

    std::vector<std::string> result;
    long idx = 0;
    for (auto& v : e->list) {
        if (idx > stop) break;
        if (idx >= start) result.push_back(v);
        idx++;
    }
    return result;
}

long long Store::llen(const std::string& key) {
    Entry* e = find_live(key);
    if (!e) return 0;
    if (e->type != ValueType::LIST) throw WrongTypeError(e->type);
    return static_cast<long long>(e->list.size());
}

// ---------------------------------------------------------------------
// hash
// ---------------------------------------------------------------------

long long Store::hset(const std::string& key, const std::string& field, const std::string& val) {
    Entry& e = get_or_create(key, ValueType::HASH);
    auto [it, inserted] = e.hash.insert_or_assign(field, val);
    (void)it;
    return inserted ? 1 : 0;
}

std::optional<std::string> Store::hget(const std::string& key, const std::string& field) {
    Entry* e = find_live(key);
    if (!e) return std::nullopt;
    if (e->type != ValueType::HASH) throw WrongTypeError(e->type);
    auto it = e->hash.find(field);
    if (it == e->hash.end()) return std::nullopt;
    return it->second;
}

long long Store::hdel(const std::string& key, const std::string& field) {
    Entry* e = find_live(key);
    if (!e) return 0;
    if (e->type != ValueType::HASH) throw WrongTypeError(e->type);
    long long removed = e->hash.erase(field) ? 1 : 0;
    if (removed && e->hash.empty()) erase_key(key);
    return removed;
}

std::vector<std::pair<std::string, std::string>> Store::hgetall(const std::string& key) {
    Entry* e = find_live(key);
    if (!e) return {};
    if (e->type != ValueType::HASH) throw WrongTypeError(e->type);
    std::vector<std::pair<std::string, std::string>> result;
    result.reserve(e->hash.size());
    for (auto& [f, v] : e->hash) result.emplace_back(f, v);
    return result;
}

// ---------------------------------------------------------------------
// maintenance
// ---------------------------------------------------------------------

size_t Store::active_expire_cycle(int max_samples) {
    int64_t t = now_ms();
    std::vector<std::string> to_expire;
    int checked = 0;
    for (auto& [key, entry] : map_) {
        if (checked >= max_samples) break;
        checked++;
        if (entry.expire_at_ms && *entry.expire_at_ms <= t) to_expire.push_back(key);
    }
    for (auto& k : to_expire) erase_key(k);
    return to_expire.size();
}

} // namespace nc
