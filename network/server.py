"""Local HTTP adapter. One native DB handle shared across bounded request threads."""
import argparse
import ctypes as c
import hmac
import json
import os
from pathlib import Path
import signal
import ssl
import struct
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

LIB = Path(__file__).resolve().parents[1] / "build/liblsm_bridge.so"
MAX_BODY = 1024 * 1024


def pack(n):
    return struct.pack("<I", n)


def field(s):
    if not isinstance(s, str):
        raise ValueError
    raw = s.encode()
    return pack(len(raw)) + raw


def values(buf):
    pos = 0
    while pos < len(buf):
        n, = struct.unpack_from("<I", buf, pos)
        pos += 4
        yield buf[pos:pos+n].decode()
        pos += n


class Engine:
    def __init__(self, directory):
        lib = self.lib = c.CDLL(str(LIB))
        lib.engine_open.argtypes = [c.c_char_p]
        lib.engine_open.restype = c.c_void_p
        lib.engine_error.restype = c.c_char_p
        lib.engine_close.argtypes = [c.c_void_p]
        lib.engine_close.restype = None
        lib.engine_call.argtypes = [c.c_void_p, c.c_int, c.c_char_p, c.c_size_t,
                                    c.POINTER(c.c_void_p), c.POINTER(c.c_size_t)]
        self.handle = lib.engine_open(os.fsencode(directory))
        if not self.handle:
            raise RuntimeError(lib.engine_error().decode(errors="replace"))

    def call(self, op, data=b""):
        out, size = c.c_void_p(), c.c_size_t()
        status = self.lib.engine_call(self.handle, op, data, len(data),
                                      c.byref(out), c.byref(size))
        if status == 1:
            return None
        if status == 2:
            raise ValueError
        if status == 3:
            raise OverflowError
        if status:
            print("Native error:", self.lib.engine_error(), file=sys.stderr)
            raise RuntimeError
        return c.string_at(out, size.value)

    def close(self):
        self.lib.engine_close(self.handle)


def mutation(item):
    if not isinstance(item, dict):
        raise ValueError
    if set(item) == {"op", "key", "value"} and item["op"] == "put":
        return pack(1) + field(item["key"]) + field(item["value"])
    if set(item) == {"op", "key"} and item["op"] == "delete":
        return pack(0) + field(item["key"])
    raise ValueError


def execute(db, req):
    if not isinstance(req, dict):
        raise ValueError
    op = req["op"]
    if op == "get" and set(req) == {"op", "key"}:
        data = db.call(1, field(req["key"]))
        return {"value": None if data is None else next(values(data))}
    if op == "scan" and set(req) == {"op", "start", "end", "limit"}:
        limit = req["limit"]
        if type(limit) is not int or not 1 <= limit <= 256:
            raise ValueError
        it = values(db.call(3, field(req["start"]) + field(req["end"]) + pack(limit)))
        return {"rows": list(zip(it, it))}
    if op == "batch" and set(req) == {"op", "items"}:
        items = req["items"]
        if not isinstance(items, list) or not 1 <= len(items) <= 1024:
            raise ValueError
        data = b"".join(map(mutation, items))
    else:
        data = mutation(req)
    db.call(2, data)
    return {"ok": True}


class Handler(BaseHTTPRequestHandler):
    def setup(self):
        self.request.settimeout(10)
        if self.server.tls:
            self.request = self.server.tls.wrap_socket(self.request, server_side=True)
        super().setup()

    def finish(self):
        try:
            super().finish()
        finally:
            if self.server.tls:
                self.request.close()

    def log_message(self, *args):
        pass

    def reply(self, status, data):
        raw = isinstance(data, bytes)
        body = data if raw else json.dumps(data, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "text/plain; version=0.0.4" if raw else "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def handle_api(self):
        if not hmac.compare_digest(self.headers.get("Authorization", "").encode(),
                                   self.server.auth):
            size = self.headers.get("Content-Length", "0")
            if size.isascii() and size.isdigit() and len(size) <= 7 and int(size) <= MAX_BODY:
                self.rfile.read(int(size))
            return self.reply(401, {"error": "unauthorized"})
        try:
            if self.command == "GET" and self.path in ("/health", "/metrics"):
                metrics = self.server.db.call(4)
                return self.reply(200, metrics if self.path == "/metrics" else {"ok": True})
            if self.command != "POST" or self.path != "/v1/kv":
                return self.reply(404, {"error": "unknown route"})
            if (self.headers.get_content_type() != "application/json" or
                    self.headers.get("Transfer-Encoding") or
                    len(self.headers.get_all("Content-Length", [])) != 1):
                raise ValueError
            n = int(self.headers["Content-Length"])
            if n <= 0 or n > MAX_BODY:
                if MAX_BODY < n <= 2 * MAX_BODY:
                    self.rfile.read(n)  # finish modest uploads before returning 413
                raise OverflowError
            body = self.rfile.read(n)
            if len(body) != n:
                raise ValueError
            reply = execute(self.server.db, json.loads(body.decode()))
        except (KeyError, ValueError, TypeError, RecursionError):
            return self.reply(400, {"error": "invalid request or non-UTF8 data"})
        except OverflowError:
            return self.reply(413, {"error": "size limit exceeded"})
        except RuntimeError:
            return self.reply(503, {"error": "engine unavailable; check before retrying"})
        self.reply(200, reply)

    do_GET = do_POST = handle_api


class Server(ThreadingHTTPServer):
    daemon_threads = False
    request_queue_size = 64

    def process_request(self, request, address):
        if not self.slots.acquire(False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, address)
        except Exception:
            self.slots.release()
            raise

    def process_request_thread(self, request, address):
        try:
            super().process_request_thread(request, address)
        finally:
            self.slots.release()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--db", default="service-v3")
    parser.add_argument("--port", type=int, default=8787)
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--cert")
    parser.add_argument("--key")
    args = parser.parse_args()
    token = os.environ.get("LSM_TOKEN", "")
    if len(token) < 32 or not token.isascii() or not token.isalnum():
        parser.error("set LSM_TOKEN to at least 32 ASCII letters/digits")
    tls = None
    if args.cert or args.key:
        if not (args.cert and args.key):
            parser.error("supply both --cert and --key")
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.minimum_version = ssl.TLSVersion.TLSv1_2
        tls.load_cert_chain(args.cert, args.key)
    if args.bind != "127.0.0.1" and not tls:
        parser.error("a non-loopback listener requires TLS")
    db = Engine(args.db)
    try:
        with Server((args.bind, args.port), Handler) as server:
            server.db, server.tls = db, tls
            server.auth = ("Bearer " + token).encode()
            server.slots = threading.BoundedSemaphore(16)
            signal.signal(signal.SIGTERM, lambda *_: threading.Thread(
                target=server.shutdown, daemon=True).start())
            print("Listening", server.server_port, flush=True)
            try:
                server.serve_forever(0.2)
            except KeyboardInterrupt:
                pass
    finally:
        db.close()


if __name__ == "__main__":
    main()
