#include "novacache/store.hpp"
#include "novacache/util.hpp"
#include <algorithm>
#include <stdexcept>

namespace nc {

Store::Store(size_t max_keys) : max_keys_(max_keys) {}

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
    touch_lru(key, it->second);
    return &it->second;
}

Store::Entry& Store::get_or_create(const std::string& key, ValueType type) {
    auto it = map_.find(key);
    if (it != map_.end() && it->second.expire_at_ms && *it->second.expire_at_ms <= now_ms()) {
        erase_key(key);
        it = map_.end();
    }
    if (it == map_.end()) {
        Entry e;
        e.type = type;
        auto [ins_it, ok] = map_.emplace(key, std::move(e));
        (void)ok;
        lru_order_.push_front(key);
        ins_it->second.lru_it = lru_order_.begin();
        evict_if_over_capacity();
        return ins_it->second;
    }
    if (it->second.type != type) throw WrongTypeError(it->second.type);
    touch_lru(key, it->second);
    return it->second;
}

void Store::touch_lru(const std::string& key, Entry& e) {
    lru_order_.erase(e.lru_it);
    lru_order_.push_front(key);
    e.lru_it = lru_order_.begin();
}

void Store::evict_if_over_capacity() {
    while (map_.size() > max_keys_ && !lru_order_.empty()) {
        erase_key(lru_order_.back());
    }
}

void Store::erase_key(const std::string& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return;
    lru_order_.erase(it->second.lru_it);
    map_.erase(it);
}

// ---------------------------------------------------------------------
// string
// ---------------------------------------------------------------------

void Store::set(const std::string& key, const std::string& val, std::optional<int64_t> expire_at_ms) {
    auto it = map_.find(key);
    if (it != map_.end()) {
        // SET always overwrites, including changing an existing key's
        // type — unlike every other command here, it never throws
        // WrongTypeError.
        lru_order_.erase(it->second.lru_it);
        map_.erase(it);
    }
    Entry e;
    e.type = ValueType::STRING;
    e.str = val;
    e.expire_at_ms = expire_at_ms;
    auto [ins_it, ok] = map_.emplace(key, std::move(e));
    (void)ok;
    lru_order_.push_front(key);
    ins_it->second.lru_it = lru_order_.begin();
    evict_if_over_capacity();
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
    std::optional<int64_t> existing_ttl;
    if (e) {
        if (e->type != ValueType::STRING) throw WrongTypeError(e->type);
        try {
            size_t consumed = 0;
            cur = std::stoll(e->str, &consumed);
            if (consumed != e->str.size()) throw std::invalid_argument("trailing garbage");
        } catch (...) {
            throw std::invalid_argument("value is not an integer or out of range");
        }
        existing_ttl = e->expire_at_ms; // INCR preserves an existing TTL, same as real Redis
    }
    long long updated = cur + delta;
    set(key, std::to_string(updated), existing_ttl);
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
