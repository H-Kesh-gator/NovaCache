"""Exercise the compiled server over two independent TCP listeners."""
import contextlib
from pathlib import Path
import socket
import subprocess
import tempfile
import time

SERVER = Path(__file__).resolve().parents[1] / "bin/novacache_server"


def free_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def frame(*args):
    values = [str(arg).encode() for arg in args]
    return b"*%d\r\n" % len(values) + b"".join(
        b"$%d\r\n" % len(value) + value + b"\r\n" for value in values
    )


def response(stream):
    line = stream.readline()
    assert line.endswith(b"\r\n"), line
    kind, value = line[:1], line[1:-2]
    if kind == b"$":
        size = int(value)
        if size == -1:
            return None
        result = stream.read(size)
        assert stream.read(2) == b"\r\n"
        return result
    if kind == b"*":
        return [response(stream) for _ in range(int(value))]
    return int(value) if kind == b":" else kind + value


@contextlib.contextmanager
def node(directory, *options):
    port = free_port()
    with subprocess.Popen([SERVER, "--port", str(port), "--aof",
                           f"{directory}/{port}.aof", *options]) as process:
        try:
            for _ in range(200):
                if process.poll() is not None:
                    raise RuntimeError("server exited during startup")
                try:
                    conn = socket.create_connection(("127.0.0.1", port), 2)
                    break
                except ConnectionRefusedError:
                    time.sleep(.01)
            else:
                raise RuntimeError("server startup timed out")
            with conn, conn.makefile("rb") as stream:
                def command(*args):
                    conn.sendall(frame(*args))
                    return response(stream)
                yield port, command, conn, stream
        finally:
            process.terminate()


def run():
    with tempfile.TemporaryDirectory() as tmp, node(tmp) as (port, primary, sock, stream):
        assert primary("SET", "before", "old") == b"+OK"
        with node(tmp, "--replicaof", "127.0.0.1", str(port)) as (_, replica, _, _):
            assert b"role:slave" in replica("INFO", "replication")
            assert replica("GET", "before") is None
            assert primary("MULTI") == b"+OK"
            assert primary("SET", "x", "3") == b"+QUEUED"
            assert primary("INCR", "x") == b"+QUEUED"
            assert replica("GET", "x") is None
            assert primary("EXEC") == [b"+OK", 4]
            assert primary("WAIT", 1, 1000) == 1
            assert replica("GET", "x") == b"4"
            assert replica("SET", "x", "5").startswith(b"-READONLY")
            assert primary("MULTI") == b"+OK"
            assert primary("DEL", "x") == b"+QUEUED"
            assert primary("DISCARD") == b"+OK"
            assert primary("GET", "x") == b"4"
            sock.sendall(frame("WAIT", 2, 30) + frame("PING"))
            assert response(stream) == 1 and response(stream) == b"+PONG"
            assert primary("SET", "short", "value", "PX", 80) == b"+OK"
            assert primary("WAIT", 1, 1000) == 1
            time.sleep(.12)
            assert replica("GET", "short") is None
    print("Transaction, replication, WAIT and expiry integration checks passed")


if __name__ == "__main__":
    run()
