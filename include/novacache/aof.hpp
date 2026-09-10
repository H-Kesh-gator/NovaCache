#pragma once
// aof.hpp — durability via an append-only file, the same idea as
// QuorumKV's WAL but with a different trade-off, worth contrasting
// directly: QuorumKV fsync'd every single committed entry because
// Raft's safety proof requires it (an acknowledged write must
// survive a crash, full stop). NovaCache has no replication to fall
// back on, so instead of paying an fsync per write, every write is
// fflush'd immediately (cheap — just hands the bytes to the OS page
// cache, so they survive THIS PROCESS crashing) while the expensive
// fsync (needed to survive a full power loss, not just a process
// crash) happens on a periodic timer — the same "appendfsync
// everysec" trade-off real Redis defaults to. The honest cost: a
// power failure can lose up to that interval's worth of writes; a
// mere process crash (SIGKILL, a segfault) loses nothing past the
// last fflush, which happens after every single command.
//
// A second design note worth surfacing: the AOF file format IS the
// RESP wire protocol — each entry is exactly the bytes a client would
// have sent. That means replay on startup is just "feed the file
// through the same RespParser connections use," rather than a
// second, separately-maintained log format.

#include <string>
#include <vector>
#include <functional>
#include <cstdio>

namespace nc {

class Aof {
public:
    explicit Aof(const std::string& path);
    ~Aof();

    // Encodes `args` as a RESP multibulk command and writes it,
    // fflush'd so it survives THIS PROCESS crashing (see aof.hpp's
    // header comment) — but not yet fsync'd, so it can still be lost
    // to a full power failure until the next flush().
    void append_command(const std::vector<std::string>& args);
    // fsync: the durability point against power loss / OS crash.
    void flush();

    // Reads the whole file and replays every command in it through
    // apply_fn, in order — used once, at startup. Returns the number
    // of commands replayed.
    size_t replay(const std::function<void(const std::vector<std::string>&)>& apply_fn);

private:
    std::string path_;
    FILE* file_ = nullptr;
};

} // namespace nc
