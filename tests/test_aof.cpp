#include "novacache/aof.hpp"
#include "novacache/store.hpp"
#include "novacache/pubsub.hpp"
#include "novacache/commands.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <unistd.h>

using namespace nc;

static int g_failures = 0;
#define CHECK(cond) \
    do { if (!(cond)) { std::cerr << "  FAIL: " << #cond << " (line " << __LINE__ << ")\n"; g_failures++; } } while (0)

static std::string tmp_path(const std::string& name) {
    std::string p = "/tmp/novacache_test_" + name + ".aof";
    int rc = std::remove(p.c_str());
    (void)rc; // fine if it didn't exist
    return p;
}

// Dispatches `args` against `store`/`pubsub`, and — mirroring exactly
// what server.cpp does for a live connection — logs it to `aof` if
// it's a write command. This is the harness both tests below drive.
static void apply_and_log(const std::vector<std::string>& args, Store& store, PubSub& pubsub, Aof& aof) {
    CommandContext ctx{store, pubsub, -1, [](int, const std::string&) {}};
    bool close = false;
    dispatch_command(args, ctx, close);
    std::string upper0 = args[0];
    for (auto& c : upper0) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (is_write_command(upper0)) aof.append_command(args);
}

void test_write_flush_replay_roundtrip() {
    std::cout << "test_write_flush_replay_roundtrip\n";
    std::string path = tmp_path("roundtrip");

    {
        Store store;
        PubSub pubsub;
        Aof aof(path);
        apply_and_log({"SET", "name", "alice"}, store, pubsub, aof);
        apply_and_log({"SET", "counter", "10"}, store, pubsub, aof);
        apply_and_log({"INCRBY", "counter", "5"}, store, pubsub, aof);
        apply_and_log({"RPUSH", "list", "a", "b", "c"}, store, pubsub, aof);
        apply_and_log({"HSET", "h", "f1", "v1"}, store, pubsub, aof);
        apply_and_log({"DEL", "name"}, store, pubsub, aof); // deleted — must NOT reappear after replay
        apply_and_log({"GET", "counter"}, store, pubsub, aof); // read-only — must NOT be logged
        aof.flush();
        // Aof's destructor runs here (simulating an orderly shutdown
        // after the last flush — the interesting crash-recovery case
        // is the torn-record test below, not this one).
    }

    // Fresh process would open the same file and replay it before
    // accepting any connections — reproduce that here.
    Store store2;
    PubSub pubsub2;
    Aof aof2(path); // re-opens in append mode; doesn't touch existing content
    CommandContext replay_ctx{store2, pubsub2, -1, [](int, const std::string&) {}};
    size_t n = aof2.replay([&](const std::vector<std::string>& args) {
        bool close = false;
        dispatch_command(args, replay_ctx, close);
    });

    CHECK(n == 6); // SET, SET, INCRBY, RPUSH, HSET, DEL are writes (6); GET is read-only and wasn't logged
    CHECK(!store2.exists("name"));               // SET then DEL — gone
    CHECK(store2.get("counter").value() == "15"); // 10 + 5
    CHECK((store2.lrange("list", 0, -1) == std::vector<std::string>{"a", "b", "c"}));
    CHECK(store2.hget("h", "f1").value() == "v1");
}

void test_torn_final_record_is_dropped_not_fatal() {
    std::cout << "test_torn_final_record_is_dropped_not_fatal (simulated crash mid-write)\n";
    std::string path = tmp_path("torn");
    {
        Store store;
        PubSub pubsub;
        Aof aof(path);
        apply_and_log({"SET", "complete", "yes"}, store, pubsub, aof);
        apply_and_log({"SET", "torn-victim", "this-should-not-survive"}, store, pubsub, aof);
        aof.flush();
    }
    // Chop a few bytes off the end — same technique as QuorumKV's WAL
    // test: a real crash mid-write leaves exactly this shape, a
    // complete prefix of records followed by one incomplete tail.
    FILE* f = std::fopen(path.c_str(), "r+b");
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fclose(f);
    int rc = truncate(path.c_str(), size - 4);
    (void)rc;

    Store store2;
    PubSub pubsub2;
    Aof aof2(path);
    CommandContext replay_ctx{store2, pubsub2, -1, [](int, const std::string&) {}};
    size_t n = aof2.replay([&](const std::vector<std::string>& args) {
        bool close = false;
        dispatch_command(args, replay_ctx, close);
    });

    CHECK(n == 1); // only the complete record survives
    CHECK(store2.get("complete").value() == "yes");
    CHECK(!store2.exists("torn-victim"));
}

int main() {
    test_write_flush_replay_roundtrip();
    test_torn_final_record_is_dropped_not_fatal();

    if (g_failures == 0) { std::cout << "ALL AOF TESTS PASSED\n"; return 0; }
    std::cout << g_failures << " CHECK(S) FAILED\n";
    return 1;
}
