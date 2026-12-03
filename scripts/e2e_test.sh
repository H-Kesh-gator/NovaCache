#!/usr/bin/env bash
# e2e_test.sh — boots the real server and drives it with the real CLI
# client (i.e. real non-blocking sockets, real RESP bytes on the
# wire, not in-process calls) to prove the whole stack works
# end-to-end: data types, TTL expiry, pub/sub, many concurrent
# clients hitting the single event-loop thread at once, and
# crash-recovery via the AOF.

set -u
cd "$(dirname "$0")/.."
BIN=./bin/novacache_server
CLI=./bin/novacache_cli
HOST=127.0.0.1
PORT=6390
LOG=/tmp/novacache_e2e.log
AOF=./data/novacache.aof

rm -f "$AOF" "$LOG"
mkdir -p data

cli() { $CLI "$HOST" "$PORT" "$@"; }

echo "== booting server =="
"$BIN" config/novacache.conf > "$LOG" 2>&1 &
SRV_PID=$!
sleep 0.5
echo "  pid $SRV_PID"

FAIL=0
check() {
    local desc="$1" got="$2" want="$3"
    if [ "$got" == "$want" ]; then
        echo "  OK   $desc"
    else
        echo "  FAIL $desc -- got '$got' want '$want'"
        FAIL=1
    fi
}

echo
echo "== strings =="
check "SET/GET"        "$(cli SET name alice)"          "OK"
check "GET"             "$(cli GET name)"                 "alice"
check "SET overwrite"   "$(cli SET name bob)"             "OK"
check "GET after overwrite" "$(cli GET name)"              "bob"
check "GET missing"     "$(cli GET nosuchkey)"             "(nil)"
check "DEL"              "$(cli DEL name)"                  "1"
check "DEL again"        "$(cli DEL name)"                  "0"
check "EXISTS missing"   "$(cli EXISTS name)"               "0"

echo
echo "== counters =="
cli SET counter 10 > /dev/null
check "INCR"     "$(cli INCR counter)"       "11"
check "INCRBY"   "$(cli INCRBY counter 9)"   "20"
check "DECRBY"   "$(cli DECRBY counter 5)"   "15"

echo
echo "== TTL / expiry =="
cli SET temp hello > /dev/null
check "TTL before EXPIRE" "$(cli TTL temp)" "-1"
cli EXPIRE temp 1 > /dev/null
sleep 1.3
check "GET after TTL expiry" "$(cli GET temp)" "(nil)"
check "TTL on gone key"      "$(cli TTL temp)" "-2"

echo
echo "== lists =="
cli RPUSH mylist a b c > /dev/null
cli LPUSH mylist z > /dev/null
check "LRANGE" "$(cli LRANGE mylist 0 -1)" "$(printf '1) z\n2) a\n3) b\n4) c')"
check "LLEN"   "$(cli LLEN mylist)"        "4"
check "LPOP"   "$(cli LPOP mylist)"        "z"

echo
echo "== hashes =="
cli HSET user:1 name carol > /dev/null
cli HSET user:1 age 29 > /dev/null
check "HGET"    "$(cli HGET user:1 name)" "carol"
check "HGETALL (order-independent)" "$(cli HGETALL user:1 | sed 's/^[0-9]*) //' | sort)" "$(printf 'name\ncarol\nage\n29' | sort)"

echo
echo "== wrong-type errors =="
check "LPUSH on a string key" "$(cli LPUSH counter x)" "(error) WRONGTYPE Operation against a key holding the wrong kind of value (is a string)"

echo
echo "== pub/sub =="
$CLI "$HOST" "$PORT" SUBSCRIBE news > /tmp/novacache_sub_out.log 2>&1 &
SUBPID=$!
sleep 0.5
PUBCOUNT=$(cli PUBLISH news "breaking story")
check "PUBLISH reaches 1 subscriber" "$PUBCOUNT" "1"
sleep 0.5
kill -9 $SUBPID 2>/dev/null
wait $SUBPID 2>/dev/null
if grep -q "breaking story" /tmp/novacache_sub_out.log; then
    echo "  OK   subscriber actually received the pushed message"
else
    echo "  FAIL subscriber did not receive the message"
    FAIL=1
    cat /tmp/novacache_sub_out.log
fi

echo
echo "== concurrency: 50 clients hitting the single event-loop thread at once =="
client_pids=()
for i in $(seq 1 50); do
    cli SET "concurrent:$i" "value-$i" > /dev/null &
    client_pids+=("$!")
done
wait "${client_pids[@]}"
OK_COUNT=0
for i in $(seq 1 50); do
    v=$(cli GET "concurrent:$i")
    [ "$v" == "value-$i" ] && OK_COUNT=$((OK_COUNT+1))
done
check "all 50 concurrent writes landed correctly" "$OK_COUNT" "50"

echo
echo "== DBSIZE before crash =="
SIZE_BEFORE=$(cli DBSIZE)
echo "  $SIZE_BEFORE keys"

echo
echo "== CHAOS: SIGKILL the server (simulated crash, no graceful shutdown) =="
kill -9 $SRV_PID
sleep 0.5

echo "== restarting — should replay the AOF and recover state =="
"$BIN" config/novacache.conf >> "$LOG" 2>&1 &
SRV_PID=$!
sleep 0.5
grep "replayed" "$LOG" | tail -1

SIZE_AFTER=$(cli DBSIZE)
check "DBSIZE recovered after crash+restart" "$SIZE_AFTER" "$SIZE_BEFORE"
check "an ordinary key survived the crash" "$(cli GET counter)" "15"
check "a hash field survived the crash" "$(cli HGET user:1 name)" "carol"
check "a deleted key stayed deleted after crash" "$(cli EXISTS name)" "0"
check "an expired key stayed expired after crash" "$(cli EXISTS temp)" "0"

echo
echo "== shutting down =="
kill -9 $SRV_PID 2>/dev/null
echo "done."
exit $FAIL
