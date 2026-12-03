#include "novacache/commands.hpp"
#include "novacache/resp.hpp"
#include "novacache/util.hpp"
#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace nc {

namespace {

std::string to_upper(const std::string& s) {
    std::string r = s;
    std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return std::toupper(c); });
    return r;
}

std::string arity_error(const std::string& cmd) {
    return resp_error("wrong number of arguments for '" + cmd + "' command");
}

// --- string ---

std::string cmd_ping(const std::vector<std::string>& a, CommandContext&) {
    if (a.size() == 1) return resp_simple_string("PONG");
    if (a.size() == 2) return resp_bulk_string(a[1]);
    return arity_error("ping");
}
std::string cmd_echo(const std::vector<std::string>& a, CommandContext&) {
    if (a.size() != 2) return arity_error("echo");
    return resp_bulk_string(a[1]);
}
std::string cmd_set(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 3 && a.size() != 5) return arity_error("set");
    std::optional<int64_t> expire_at;
    if (a.size() == 5) {
        std::string opt = to_upper(a[3]);
        long long num;
        try { num = std::stoll(a[4]); } catch (...) { return resp_error("value is not an integer or out of range"); }
        if (opt == "EX") expire_at = now_ms() + num * 1000;
        else if (opt == "PXAT") expire_at = now_ms() + (num - wall_ms());
        else if (opt == "PX") expire_at = now_ms() + num;
        else return resp_error("syntax error");
    }
    ctx.store.set(a[1], a[2], expire_at);
    return resp_simple_string("OK");
}
std::string cmd_get(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("get");
    auto v = ctx.store.get(a[1]);
    return v ? resp_bulk_string(*v) : resp_null_bulk();
}
std::string cmd_incrby(const std::vector<std::string>& a, CommandContext& ctx, long long sign) {
    if (a.size() != 3) return arity_error("incrby/decrby");
    long long delta;
    try { delta = std::stoll(a[2]); } catch (...) { return resp_error("value is not an integer or out of range"); }
    return resp_integer(ctx.store.incr_by(a[1], sign * delta));
}
std::string cmd_incr(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("incr");
    return resp_integer(ctx.store.incr_by(a[1], 1));
}
std::string cmd_decr(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("decr");
    return resp_integer(ctx.store.incr_by(a[1], -1));
}

// --- generic ---

std::string cmd_del(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() < 2) return arity_error("del");
    long long count = 0;
    for (size_t i = 1; i < a.size(); i++) if (ctx.store.del(a[i])) count++;
    return resp_integer(count);
}
std::string cmd_exists(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() < 2) return arity_error("exists");
    long long count = 0;
    for (size_t i = 1; i < a.size(); i++) if (ctx.store.exists(a[i])) count++;
    return resp_integer(count);
}
std::string cmd_expire(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 3) return arity_error("expire");
    long long secs;
    try { secs = std::stoll(a[2]); } catch (...) { return resp_error("value is not an integer or out of range"); }
    if (to_upper(a[0]) == "PEXPIREAT") {
        if (secs <= wall_ms()) return resp_integer(ctx.store.del(a[1]) ? 1 : 0);
        return resp_integer(ctx.store.expire(a[1], secs - wall_ms()) ? 1 : 0);
    }
    return resp_integer(ctx.store.expire(a[1], secs * 1000) ? 1 : 0);
}
std::string cmd_ttl(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("ttl");
    auto t = ctx.store.ttl_ms(a[1]);
    if (!t) return resp_integer(-2);       // key does not exist
    if (*t == -1) return resp_integer(-1);  // exists, no TTL
    return resp_integer((*t + 999) / 1000); // round up to whole seconds
}
std::string cmd_type(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("type");
    try {
        return resp_simple_string(type_name(ctx.store.type_of(a[1])));
    } catch (const std::out_of_range&) {
        return resp_simple_string("none");
    }
}
std::string cmd_dbsize(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 1) return arity_error("dbsize");
    return resp_integer(static_cast<long long>(ctx.store.key_count()));
}

// --- list ---

std::string cmd_lpush(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() < 3) return arity_error("lpush");
    return resp_integer(ctx.store.lpush(a[1], std::vector<std::string>(a.begin() + 2, a.end())));
}
std::string cmd_rpush(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() < 3) return arity_error("rpush");
    return resp_integer(ctx.store.rpush(a[1], std::vector<std::string>(a.begin() + 2, a.end())));
}
std::string cmd_lpop(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("lpop");
    auto v = ctx.store.lpop(a[1]);
    return v ? resp_bulk_string(*v) : resp_null_bulk();
}
std::string cmd_rpop(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("rpop");
    auto v = ctx.store.rpop(a[1]);
    return v ? resp_bulk_string(*v) : resp_null_bulk();
}
std::string cmd_lrange(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 4) return arity_error("lrange");
    long start, stop;
    try { start = std::stol(a[2]); stop = std::stol(a[3]); }
    catch (...) { return resp_error("value is not an integer or out of range"); }
    return resp_bulk_array(ctx.store.lrange(a[1], start, stop));
}
std::string cmd_llen(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("llen");
    return resp_integer(ctx.store.llen(a[1]));
}

// --- hash ---

std::string cmd_hset(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 4) return arity_error("hset");
    return resp_integer(ctx.store.hset(a[1], a[2], a[3]));
}
std::string cmd_hget(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 3) return arity_error("hget");
    auto v = ctx.store.hget(a[1], a[2]);
    return v ? resp_bulk_string(*v) : resp_null_bulk();
}
std::string cmd_hdel(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 3) return arity_error("hdel");
    return resp_integer(ctx.store.hdel(a[1], a[2]));
}
std::string cmd_hgetall(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 2) return arity_error("hgetall");
    auto pairs = ctx.store.hgetall(a[1]);
    std::vector<std::string> flat;
    flat.reserve(pairs.size() * 2);
    for (auto& [f, v] : pairs) { flat.push_back(f); flat.push_back(v); }
    return resp_bulk_array(flat);
}

// --- pub/sub ---

std::string cmd_subscribe(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() < 2) return arity_error("subscribe");
    std::string reply;
    for (size_t i = 1; i < a.size(); i++) {
        ctx.pubsub.subscribe(ctx.conn_fd, a[i]);
        long long total = static_cast<long long>(ctx.pubsub.subscribed_channel_count(ctx.conn_fd));
        reply += resp_array_header(3) + resp_bulk_string("subscribe") + resp_bulk_string(a[i]) + resp_integer(total);
    }
    return reply;
}
std::string cmd_unsubscribe(const std::vector<std::string>& a, CommandContext& ctx) {
    std::vector<std::string> channels(a.begin() + (a.size() > 1 ? 1 : 0), a.end());
    if (channels.empty()) channels = ctx.pubsub.channels_of(ctx.conn_fd); // no args = unsubscribe from everything
    std::string reply;
    for (auto& ch : channels) {
        ctx.pubsub.unsubscribe(ctx.conn_fd, ch);
        long long total = static_cast<long long>(ctx.pubsub.subscribed_channel_count(ctx.conn_fd));
        reply += resp_array_header(3) + resp_bulk_string("unsubscribe") + resp_bulk_string(ch) + resp_integer(total);
    }
    if (reply.empty()) reply = resp_array_header(3) + resp_bulk_string("unsubscribe") + resp_null_bulk() + resp_integer(0);
    return reply;
}
std::string cmd_publish(const std::vector<std::string>& a, CommandContext& ctx) {
    if (a.size() != 3) return arity_error("publish");
    return resp_integer(ctx.pubsub.publish(a[1], a[2], ctx.send_to_fd));
}

using Handler = std::string (*)(const std::vector<std::string>&, CommandContext&);

const std::unordered_map<std::string, Handler>& command_table() {
    static const std::unordered_map<std::string, Handler> table = {
        {"PING", cmd_ping}, {"ECHO", cmd_echo},
        {"SET", cmd_set}, {"GET", cmd_get},
        {"INCR", cmd_incr}, {"DECR", cmd_decr},
        {"INCRBY", [](const std::vector<std::string>& a, CommandContext& c) { return cmd_incrby(a, c, 1); }},
        {"DECRBY", [](const std::vector<std::string>& a, CommandContext& c) { return cmd_incrby(a, c, -1); }},
        {"DEL", cmd_del}, {"EXISTS", cmd_exists},
        {"EXPIRE", cmd_expire}, {"PEXPIREAT", cmd_expire}, {"TTL", cmd_ttl}, {"TYPE", cmd_type}, {"DBSIZE", cmd_dbsize},
        {"LPUSH", cmd_lpush}, {"RPUSH", cmd_rpush}, {"LPOP", cmd_lpop}, {"RPOP", cmd_rpop},
        {"LRANGE", cmd_lrange}, {"LLEN", cmd_llen},
        {"HSET", cmd_hset}, {"HGET", cmd_hget}, {"HDEL", cmd_hdel}, {"HGETALL", cmd_hgetall},
        {"SUBSCRIBE", cmd_subscribe}, {"UNSUBSCRIBE", cmd_unsubscribe}, {"PUBLISH", cmd_publish},
    };
    return table;
}

const std::unordered_set<std::string>& write_commands() {
    static const std::unordered_set<std::string> s = {
        "SET", "DEL", "EXPIRE", "PEXPIREAT", "INCR", "DECR", "INCRBY", "DECRBY",
        "LPUSH", "RPUSH", "LPOP", "RPOP", "HSET", "HDEL",
    };
    return s;
}

} // namespace

std::string dispatch_command(const std::vector<std::string>& args, CommandContext& ctx, bool& should_close) {
    should_close = false;
    if (args.empty()) return "";

    std::string cmd = to_upper(args[0]);
    if (cmd == "QUIT") {
        should_close = true;
        return resp_simple_string("OK");
    }

    auto& table = command_table();
    auto it = table.find(cmd);
    if (it == table.end()) {
        return resp_error("unknown command '" + args[0] + "'");
    }
    try {
        return it->second(args, ctx);
    } catch (const WrongTypeError& e) {
        return resp_error_raw(e.what());
    } catch (const std::exception& e) {
        return resp_error(e.what());
    }
}

bool is_write_command(const std::string& upper_name) {
    return write_commands().count(upper_name) > 0;
}

} // namespace nc
