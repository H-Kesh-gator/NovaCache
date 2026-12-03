# 🚀 NovaCache

Redis-like in-memory key-value store in C++17 with epoll, RESP protocol, AOF persistence, pub/sub, and TTL expiry.

## Primary and replica walkthrough

This C++17 implementation follows the Redis server, transaction, replication and
deployment exercises in [Chaitanya Sharma’s tutorial](https://dev.azure.com/ChaitanyaDSharma/Codecrafters/_git/codecrafters-redis-java-yt).

Build from source and start these processes in separate terminals:

```sh
make -B -j2 all test
./bin/novacache_server --port 6379 --aof /tmp/novacache-primary.aof
./bin/novacache_server --port 6380 --replicaof 127.0.0.1 6379 --aof /tmp/novacache-replica.aof
```

In one interactive primary connection, send `MULTI`, `SET counter 10`,
`INCR counter` and `EXEC`. The two replies are returned together.
`DISCARD` drops that connection’s queue. Use `WAIT 1 1000` on the same
connection, then `GET counter` on the replica. `INFO replication` reports its
role, replication ID and byte offset. Run `python3 tests/test_replication.py`
for the two-process integration test.

The startup handshake uses PING, REPLCONF and PSYNC. FULLRESYNC sends an
empty RDB. A newly joined replica receives subsequent writes only; old keys
are not backfilled. A disconnected replica exits and must restart. WAIT counts
applied stream offsets; an acknowledgement is not a disk durability guarantee.
Transaction queues run without interleaving on the primary. The AOF and replica
stream record individual successful writes, so a crash can interrupt a batch.

### Containers, kind and Helm

```sh
docker compose up --build
# Or deploy both roles to a local Kubernetes cluster:
kind create cluster --name novacache
docker build -f docker/Dockerfile -t novacache:local .
kind load docker-image novacache:local --name novacache
helm upgrade --install demo deploy/chart --wait
kubectl port-forward svc/demo-primary 6379:6379
```

The chart creates a Deployment and Service for each role. Its storage is ephemeral.
Azure Pipelines runs the C++ build and tests and builds the image. For registry
publishing, configure a Docker registry service connection and set
`publishImage=true`, `registryServiceConnection`, and `imageRepository`.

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
- ⏱️ TTL deadlines checked on key access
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
- **store.hpp** — key-value store + TTL
- **pubsub.hpp** — pub/sub subscriptions
- **aof.hpp** — append-only persistence + replay
- **commands.hpp** — command dispatch table
- **server.hpp** — main orchestrator

**Why single-threaded?** One epoll event loop handles thousands of concurrent clients without burning 8MB stack per connection (thread-per-connection waste). Commands serialize naturally, zero race conditions.

**Why AOF durability?** fflush per write survives process crashes; fsync survives power loss. Validated by SIGKILL'ing the server mid-write.

## 📝 License

MIT


---

## Repo layout

```
NovaCache/
├── include/novacache/
│   ├── util.hpp          logging + monotonic time
│   ├── event_loop.hpp     epoll wrapper: fd readiness callbacks + timers
│   ├── resp.hpp             RESP protocol: incremental parser + reply encoders
│   ├── value.hpp               the string/list/hash tagged union + WrongTypeError
│   ├── store.hpp                  the key space: types, TTL
│   ├── pubsub.hpp                    channel subscriptions + publish fan-out
│   ├── aof.hpp                          durable command log + startup replay
│   ├── commands.hpp                        command table -> Store/PubSub calls
│   └── server.hpp                             ties it all together, one listener
├── src/                  .cpp implementations, plus main.cpp
├── client/cli.cpp        a small RESP client (one-shot or interactive REPL)
├── tests/
│   ├── test_store.cpp     TTL expiry, all three data types
│   ├── test_resp.cpp        parser correctness under worst-case byte-by-byte feeding
│   └── test_aof.cpp           write/flush/replay + a simulated torn-write crash
├── scripts/e2e_test.sh   full live run: real server, real sockets, real SIGKILL
├── config/novacache.conf
├── docker/Dockerfile, docker-compose.yml
└── Makefile
```

## Building and running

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

## Design decisions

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

---

## Scope and limitations

- **No Redis data types beyond string/list/hash** — no sets, sorted
  sets, streams, or bitmaps. The three implemented are enough to show
  multi-type dispatch without the project ballooning.
- **Capacity** — live keys remain in memory until deleted. Expired keys are reclaimed on access. Configure an external memory limit when deploying.
- **Replication scope** — one primary, independent read-only replicas, and no automatic failover.
- **No AUTH/ACLs, no TLS** — plaintext RESP only.
- **Transaction scope** — per-client queues for data commands; WATCH and Lua scripting are outside the implementation.
- **List/range operations are O(n)** — `lrange`/`lpush`/`rpush` walk
  a `std::deque`, not a skip-list-backed structure; fine at the
  scale this project targets, not what a production list type would use.

