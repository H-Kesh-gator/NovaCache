# 🚀 NovaCache

Redis-like in-memory key-value store in C++17 with epoll, RESP protocol, AOF persistence, pub/sub, TTL, and LRU eviction.

## 🏃 How to Run

**Prerequisites:** Linux, g++, make

```bash
# Build
make

# Start server
./bin/novacache_server config/novacache.conf &

# Interactive CLI
./bin/novacache_cli 127.0.0.1 6390

# One-shot command
./bin/novacache_cli 127.0.0.1 6390 SET foo bar
./bin/novacache_cli 127.0.0.1 6390 GET foo
```

## 🎯 Features

- ⚡ Non-blocking epoll (single-threaded, Redis/Nginx model)
- 📡 RESP Protocol (redis-cli compatible)
- 💾 AOF Persistence (fflush per write + periodic fsync)
- 🔄 Pub/Sub (real-time messaging)
- ⏱️ TTL & LRU (key expiry + O(1) eviction)
- 🔐 Multiple Types (Strings, Lists, Hashes)
- 🔒 Zero Mutexes (single-threaded, lock-free)

## 📖 Command Examples

```bash
SET key value            LPUSH list a b c      HSET hash f1 v1
GET key                  LRANGE list 0 -1      HGET hash f1
INCR counter             LPOP list             HGETALL hash
EXPIRE key 10            LLEN list             
TTL key                  LINDEX list 0         
DBSIZE                   RPUSH list x
DEL key
```

## 🧪 Testing

```bash
make test                      # Unit tests (store, RESP, AOF)
./scripts/e2e_test.sh         # E2E test with crash recovery
```

## 🐳 Docker

```bash
docker compose up --build
docker compose run --rm cli SET foo bar
docker compose kill -s SIGKILL novacache    # Crash test
docker compose up -d novacache              # Recovery test
```

## 📁 Architecture

- **event_loop.hpp** — epoll wrapper + callbacks
- **resp.hpp** — RESP protocol parser
- **store.hpp** — key-value store + TTL + LRU
- **pubsub.hpp** — pub/sub subscriptions
- **aof.hpp** — append-only persistence + replay
- **commands.hpp** — command dispatch table
- **server.hpp** — main orchestrator

**Why single-threaded?** One epoll event loop handles thousands of concurrent clients without burning 8MB stack per connection (thread-per-connection waste). Commands serialize naturally, zero race conditions.

**Why AOF durability?** fflush per write survives process crashes; fsync survives power loss. Validated by SIGKILL'ing the server mid-write.

## 📝 License

MIT

---

## 1. Suggested resume bullets

```
NovaCache — Single-Node In-Memory Data Store (Redis-style)
C++17 · epoll / Non-Blocking I/O · RESP Protocol · Pub/Sub · AOF Persistence

• Built an in-memory key-value store on a single-threaded, epoll-based event
  loop (the same non-blocking reactor model as Redis/Nginx/libuv) handling
  many concurrent client connections without a thread per connection.
• Implemented the real Redis Serialization Protocol (RESP) with an
  incremental parser that correctly reassembles commands split arbitrarily
  across non-blocking reads, supporting string, list, and hash types.
• Built TTL expiry (lazy + active sampling) and O(1) LRU eviction via an
  intrusive doubly-linked list, plus a publish/subscribe system for
  real-time channel messaging.
• Implemented AOF (append-only file) persistence with a two-tier durability
  model — fflush per write (survives a process crash) and periodic fsync
  (survives power loss) — verified with an automated test that SIGKILLs the
  server mid-write and confirms state recovers correctly on restart.
```

---

## 2. Repo layout

```
NovaCache/
├── include/novacache/
│   ├── util.hpp          logging + monotonic time
│   ├── event_loop.hpp     epoll wrapper: fd readiness callbacks + timers
│   ├── resp.hpp             RESP protocol: incremental parser + reply encoders
│   ├── value.hpp               the string/list/hash tagged union + WrongTypeError
│   ├── store.hpp                  the key space: types, TTL, LRU eviction
│   ├── pubsub.hpp                    channel subscriptions + publish fan-out
│   ├── aof.hpp                          durable command log + startup replay
│   ├── commands.hpp                        command table -> Store/PubSub calls
│   └── server.hpp                             ties it all together, one listener
├── src/                  .cpp implementations, plus main.cpp
├── client/cli.cpp        a small RESP client (one-shot or interactive REPL)
├── tests/
│   ├── test_store.cpp     TTL expiry, LRU eviction, all three data types
│   ├── test_resp.cpp        parser correctness under worst-case byte-by-byte feeding
│   └── test_aof.cpp           write/flush/replay + a simulated torn-write crash
├── scripts/e2e_test.sh   full live run: real server, real sockets, real SIGKILL
├── config/novacache.conf
├── docker/Dockerfile, docker-compose.yml
└── Makefile
```

## 3. Building and running

```bash
make                 # bin/novacache_server, bin/novacache_cli
make test             # unit tests

./bin/novacache_server config/novacache.conf &
./bin/novacache_cli 127.0.0.1 6390 SET foo bar
./bin/novacache_cli 127.0.0.1 6390 GET foo
./bin/novacache_cli 127.0.0.1 6390            # interactive REPL

./scripts/e2e_test.sh   # boots the server, exercises every command family,
                         # kills it, restarts it, and checks the AOF recovered state
```

### Docker Compose

```bash
docker compose up --build
docker compose run --rm cli SET foo bar
docker compose run --rm cli GET foo
docker compose kill -s SIGKILL novacache   # crash it
docker compose up -d novacache              # AOF replay recovers state
```

---

## 4. Design decisions worth being able to explain

**Why an epoll event loop instead of a thread per connection (which
is what QuorumKV does)?** A blocking thread-per-connection model
burns a full OS thread — and typically an ~8MB reserved stack — per
client, and every I/O wait is a context switch. `epoll_wait()` lets
one thread ask the kernel "which of these thousands of sockets
actually have data right now?" and only touch the ones that do. This
is exactly how Redis, Nginx, and Node's libuv work. The real cost,
worth stating plainly: one slow command handler stalls every other
client, since there's no parallelism to fall back on — which is also
true of real single-threaded Redis, for the same reason.

**Why does the Store have zero mutexes?** Because it only ever runs
on the event loop's one thread. Every command handler runs to
completion before the next one starts — there's no interleaving to
protect against. This is a direct, load-bearing consequence of the
single-threaded architecture, not an oversight; introducing a thread
pool later would mean introducing locking here too.

**Why fflush on every AOF write but fsync only periodically?** These
answer two different failure modes. `fflush()` moves bytes out of the
C library's own userspace buffer into the OS page cache — cheap, no
disk wait — and is enough for the data to survive *this process*
dying (a crash, a SIGKILL). `fsync()` is what forces those bytes onto
the physical disk, which is the only thing that survives a *power
failure* or kernel panic, and it's comparatively expensive, so it
only runs on a timer. Getting this distinction wrong was a real bug
during development — an earlier version only fflush'd periodically
too, so a SIGKILL between timer ticks lost data that had never even
left the process, not just data that hadn't hit disk. The fix (and
the test that catches it) is in `aof.cpp` / `scripts/e2e_test.sh`.

**Why is RESP parsing a state machine that "tries and fails" instead
of blocking until a full command arrives?** Because on a non-blocking
socket there's no blocking to do — `recv()` returns whatever bytes
happen to be available right now, which might be half a command, one
command, or five. `try_parse_command()` is written to be safely
retried: it either fully consumes one complete command or touches
nothing at all, so partial data just waits for the next `feed()`
without corrupting state. `tests/test_resp.cpp` proves this by
feeding a command one byte at a time.

**Why LRU by key count instead of measured memory?** Simplicity —
sizing a string vs. a list vs. a hash accurately would need real
memory accounting per type. A key-count cap is an honest
simplification, not a hidden one: it's called out in `store.hpp` and
worth naming unprompted if asked "what would you change for
production."

---

## 5. Explicit scope cuts

- **No Redis data types beyond string/list/hash** — no sets, sorted
  sets, streams, or bitmaps. The three implemented are enough to show
  multi-type dispatch without the project ballooning.
- **No memory-accurate eviction** — capacity is enforced by key
  count, not bytes (see above).
- **No clustering/replication** — this is intentionally the
  single-node counterpart to QuorumKV, not a competitor to it.
- **No AUTH/ACLs, no TLS** — plaintext RESP only.
- **No Lua scripting, no transactions (MULTI/EXEC)** — real Redis's
  biggest feature surface beyond what's here.
- **List/range operations are O(n)** — `lrange`/`lpush`/`rpush` walk
  a `std::deque`, not a skip-list-backed structure; fine at the
  scale this project targets, not what a production list type would use.

---

## 6. Likely interview questions

- *"Walk me through what happens when a client sends `SET foo bar`."*
  → `on_readable` (server.cpp) reads whatever bytes are available →
  `RespParser::try_parse_command` (resp.cpp) assembles them into
  `["SET","foo","bar"]` once complete → `dispatch_command`
  (commands.cpp) looks up the handler, calls `Store::set` → the reply
  is queued via `queue_write`, which tries an immediate `send()`
  before falling back to waiting for `EPOLLOUT` → `is_write_command`
  says yes, so the command is appended (and fflush'd) to the AOF.
- *"What happens if two clients write the same key at the same
  moment?"* → They can't, structurally — there's one thread, so
  "at the same moment" isn't possible; whichever command's bytes
  finish arriving and get parsed first is simply processed first,
  same as any single-threaded server.
- *"How do you know the crash-recovery story actually works and
  isn't just believed to work?"* → Good, honest answer: it didn't,
  at first — the fflush/fsync split above was found and fixed by
  actually SIGKILLing a live server mid-write and checking the
  restarted state, not by code review alone. That live test is now
  `scripts/e2e_test.sh`'s chaos section, specifically so the claim
  stays checked rather than assumed.
