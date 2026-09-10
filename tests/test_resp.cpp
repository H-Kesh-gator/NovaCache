#include "novacache/resp.hpp"
#include <cassert>
#include <iostream>

using namespace nc;

static int g_failures = 0;
#define CHECK(cond) \
    do { if (!(cond)) { std::cerr << "  FAIL: " << #cond << " (line " << __LINE__ << ")\n"; g_failures++; } } while (0)

void test_full_command_parses_in_one_shot() {
    std::cout << "test_full_command_parses_in_one_shot\n";
    RespParser p;
    std::string wire = "*3\r\n$3\r\nSET\r\n$3\r\nfoo\r\n$3\r\nbar\r\n";
    p.feed(wire.data(), wire.size());

    std::vector<std::string> args;
    CHECK(p.try_parse_command(args));
    CHECK((args == std::vector<std::string>{"SET", "foo", "bar"}));
    CHECK(!p.has_error());
    CHECK(p.buffered_bytes() == 0); // fully consumed
}

void test_byte_by_byte_feeding() {
    std::cout << "test_byte_by_byte_feeding (worst-case chunking)\n";
    RespParser p;
    std::string wire = "*2\r\n$4\r\nECHO\r\n$5\r\nhello\r\n";
    std::vector<std::string> args;

    // Feed one byte at a time — try_parse_command must return false
    // (need more data) for every prefix and only succeed once the
    // final byte arrives, without ever consuming a partial command.
    for (size_t i = 0; i + 1 < wire.size(); i++) {
        p.feed(&wire[i], 1);
        CHECK(!p.try_parse_command(args));
        CHECK(!p.has_error());
    }
    p.feed(&wire.back(), 1);
    CHECK(p.try_parse_command(args));
    CHECK((args == std::vector<std::string>{"ECHO", "hello"}));
}

void test_two_commands_in_one_feed() {
    std::cout << "test_two_commands_in_one_feed (pipelining)\n";
    RespParser p;
    std::string wire = "*1\r\n$4\r\nPING\r\n*1\r\n$4\r\nPING\r\n";
    p.feed(wire.data(), wire.size());

    std::vector<std::string> args;
    CHECK(p.try_parse_command(args));
    CHECK((args == std::vector<std::string>{"PING"}));
    CHECK(p.try_parse_command(args));
    CHECK((args == std::vector<std::string>{"PING"}));
    CHECK(!p.try_parse_command(args)); // nothing left
    CHECK(!p.has_error());
}

void test_malformed_header_sets_error() {
    std::cout << "test_malformed_header_sets_error\n";
    RespParser p;
    std::string wire = "not-resp-at-all\r\n";
    p.feed(wire.data(), wire.size());
    std::vector<std::string> args;
    CHECK(!p.try_parse_command(args));
    CHECK(p.has_error());
}

void test_response_encoders() {
    std::cout << "test_response_encoders\n";
    CHECK(resp_simple_string("OK") == "+OK\r\n");
    CHECK(resp_error("bad") == "-ERR bad\r\n");
    CHECK(resp_error_raw("WRONGTYPE x") == "-WRONGTYPE x\r\n");
    CHECK(resp_integer(42) == ":42\r\n");
    CHECK(resp_bulk_string("hi") == "$2\r\nhi\r\n");
    CHECK(resp_null_bulk() == "$-1\r\n");
    CHECK(resp_bulk_array({"a", "bb"}) == "*2\r\n$1\r\na\r\n$2\r\nbb\r\n");
}

int main() {
    test_full_command_parses_in_one_shot();
    test_byte_by_byte_feeding();
    test_two_commands_in_one_feed();
    test_malformed_header_sets_error();
    test_response_encoders();

    if (g_failures == 0) { std::cout << "ALL RESP TESTS PASSED\n"; return 0; }
    std::cout << g_failures << " CHECK(S) FAILED\n";
    return 1;
}
