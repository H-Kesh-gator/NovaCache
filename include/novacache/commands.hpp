#pragma once
// commands.hpp — maps a parsed command (args[0] = name, args[1..] =
// arguments — the same layout RESP hands us) onto Store/PubSub calls
// and a RESP-encoded reply. Deliberately knows nothing about sockets,
// the event loop, or the AOF: server.cpp owns the decision of WHEN to
// call this and whether to persist the command afterward, which is
// why is_write_command() is exposed separately rather than handled
// inside dispatch_command itself.

#include <string>
#include <vector>
#include <functional>
#include "store.hpp"
#include "pubsub.hpp"

namespace nc {

struct CommandContext {
    Store& store;
    PubSub& pubsub;
    int conn_fd; // -1 during AOF replay, where there's no real connection
    std::function<void(int fd, const std::string& bytes)> send_to_fd; // pub/sub fan-out
};

// Executes one command, returning the bytes to write back to the
// issuing connection. Sets should_close=true only for QUIT.
std::string dispatch_command(const std::vector<std::string>& args, CommandContext& ctx, bool& should_close);

// True for commands whose effect on the key space should survive a
// restart — server.cpp calls this after a successful dispatch to
// decide whether to log the command to the AOF.
bool is_write_command(const std::string& upper_name);

} // namespace nc
