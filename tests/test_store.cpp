#include "novacache/store.hpp"
#include "novacache/util.hpp"
#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>

using namespace nc;

static int g_failures = 0;
#define CHECK(cond) \
    do { if (!(cond)) { std::cerr << "  FAIL: " << #cond << " (line " << __LINE__ << ")\n"; g_failures++; } } while (0)

void test_string_ops() {
    std::cout << "test_string_ops\n";
    Store s;
    CHECK(!s.get("k").has_value());
    s.set("k", "v1");
    CHECK(s.get("k").value() == "v1");
    s.set("k", "v2"); // overwrite
    CHECK(s.get("k").value() == "v2");
    CHECK(s.exists("k"));
    CHECK(s.del("k"));
    CHECK(!s.del("k")); // already gone
    CHECK(!s.exists("k"));
}

void test_incr() {
    std::cout << "test_incr\n";
    Store s;
    CHECK(s.incr_by("counter", 1) == 1);
    CHECK(s.incr_by("counter", 5) == 6);
    CHECK(s.incr_by("counter", -2) == 4);
    s.set("notanum", "abc");
    bool threw = false;
    try { s.incr_by("notanum", 1); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
}

void test_ttl_and_lazy_expiry() {
    std::cout << "test_ttl_and_lazy_expiry\n";
    Store s;
    s.set("k", "v");
    CHECK(s.ttl_ms("k").value() == -1); // no TTL yet
    CHECK(s.expire("k", 50));           // 50ms TTL
    CHECK(s.ttl_ms("k").value() > 0);
    CHECK(s.get("k").has_value());      // still alive

    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    CHECK(!s.get("k").has_value());     // lazily expired on access
    CHECK(!s.exists("k"));
    CHECK(!s.ttl_ms("k").has_value());  // key is gone entirely now
}

void test_active_expire_cycle() {
    std::cout << "test_active_expire_cycle\n";
    Store s;
    for (int i = 0; i < 5; i++) {
        s.set("exp" + std::to_string(i), "v");
        s.expire("exp" + std::to_string(i), 20);
    }
    s.set("permanent", "v"); // no TTL — must survive the sweep
    CHECK(s.key_count() == 6);

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    size_t reaped = s.active_expire_cycle(100);
    CHECK(reaped == 5);
    CHECK(s.key_count() == 1);
    CHECK(s.exists("permanent"));
}

void test_wrong_type() {
    std::cout << "test_wrong_type\n";
    Store s;
    s.set("str", "v");
    bool threw = false;
    try { s.lpush("str", {"a"}); } catch (const WrongTypeError&) { threw = true; }
    CHECK(threw);

    s.rpush("list", {"a", "b"});
    threw = false;
    try { s.get("list"); } catch (const WrongTypeError&) { threw = true; }
    CHECK(threw);
}

void test_list_ops() {
    std::cout << "test_list_ops\n";
    Store s;
    CHECK(s.rpush("l", {"a", "b", "c"}) == 3); // l = [a, b, c]
    CHECK(s.lpush("l", {"x", "y"}) == 5);       // each pushed to front in order -> l = [y, x, a, b, c]
    auto all = s.lrange("l", 0, -1);
    std::vector<std::string> expect = {"y", "x", "a", "b", "c"};
    CHECK(all == expect);
    CHECK(s.llen("l") == 5);

    CHECK(s.lpop("l").value() == "y");
    CHECK(s.rpop("l").value() == "c");
    CHECK(s.llen("l") == 3);

    // emptying a list deletes the key entirely
    s.lpop("l"); s.lpop("l"); s.lpop("l");
    CHECK(!s.exists("l"));
    CHECK(!s.lpop("l").has_value());
}

void test_hash_ops() {
    std::cout << "test_hash_ops\n";
    Store s;
    CHECK(s.hset("h", "f1", "v1") == 1); // new field
    CHECK(s.hset("h", "f1", "v1b") == 0); // overwrite, not new
    CHECK(s.hget("h", "f1").value() == "v1b");
    CHECK(!s.hget("h", "missing").has_value());
    s.hset("h", "f2", "v2");
    auto all = s.hgetall("h");
    CHECK(all.size() == 2);
    CHECK(s.hdel("h", "f1") == 1);
    CHECK(s.hdel("h", "f2") == 1);
    CHECK(!s.exists("h")); // emptied hash deletes the key, like an emptied list
}

void test_lfu_eviction() {
    std::cout << "test_lfu_eviction\n";
    Store s(/*max_keys=*/3);
    s.set("a", "1");
    s.set("b", "2");
    s.set("c", "3");
    CHECK(s.key_count() == 3);

    s.get("a"); // a becomes hot; b and c tie, so the older b loses
    s.set("d", "4"); // over capacity — must evict b

    CHECK(s.key_count() == 3);
    CHECK(s.exists("a"));
    CHECK(!s.exists("b")); // evicted
    CHECK(s.exists("c"));
    CHECK(s.exists("d"));
    Store mixed(2);
    mixed.lpush("hot", {"keep"});
    mixed.llen("hot");
    mixed.llen("hot");
    mixed.hset("recent", "f", "1");
    mixed.hget("recent", "f");
    mixed.set("new", "value");
    CHECK(!mixed.exists("recent"));
    CHECK(mixed.llen("hot") == 1);
    CHECK(mixed.get("new").value() == "value");

    mixed.set("hot", "overwritten");
    mixed.set("newer", "2");
    CHECK(mixed.get("hot").value() == "overwritten");
    CHECK(!mixed.exists("new"));
}

int main() {
    test_string_ops();
    test_incr();
    test_ttl_and_lazy_expiry();
    test_active_expire_cycle();
    test_wrong_type();
    test_list_ops();
    test_hash_ops();
    test_lfu_eviction();

    if (g_failures == 0) { std::cout << "ALL STORE TESTS PASSED\n"; return 0; }
    std::cout << g_failures << " CHECK(S) FAILED\n";
    return 1;
}
