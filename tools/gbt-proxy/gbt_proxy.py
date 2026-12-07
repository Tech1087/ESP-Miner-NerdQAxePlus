#!/usr/bin/env python3
"""gbt-proxy: solo mining from this node's Bitcoin Core for a NerdQX on the LAN, while Core's
RPC stays on localhost with its cookie login.

    NerdQX  --HTTP, miner login, 5 calls-->  gbt-proxy (LAN IP:8335)  --cookie-->  bitcoind (127.0.0.1:8332)

- Only the five calls the firmware's "Bitcoin Core (solo)" protocol uses are passed on:
  getblocktemplate, submitblock, waitfornewblock, getbestblockhash, getmininginfo.
  Anything else (other methods, batches, GET) is refused here and never reaches bitcoind.
- Only the allowed addresses may connect (the miner; plus this machine for the self-test).
- The miner logs in with its own login (a random token in a root-owned file), not with the
  node's credentials. The cookie never leaves this machine and is re-read on every call,
  so a bitcoind restart (new cookie) needs nothing here.
- Answers are streamed through unchanged, keeping Content-Length (a mainnet template is a few
  MB; the firmware sizes its buffer from it).
- Bitcoin Core's IPC socket (ipcbind=unix, used by Mujina) is not touched.

Python 3 standard library only. Settings come from the environment (gbt-proxy.env):
  GBT_PROXY_LISTEN   address to listen on (the node's LAN IP)
  GBT_PROXY_PORT     port (8335)
  GBT_PROXY_ALLOW    comma separated addresses / networks allowed to connect
  GBT_PROXY_LOGIN    file holding the miner login "user:password"
  BITCOIN_COOKIE     bitcoind's .cookie file
  BITCOIN_RPC        bitcoind's RPC address (127.0.0.1:8332)
"""
import base64
import hmac
import http.client
import ipaddress
import json
import os
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

VERSION = "1.0"
ALLOWED_METHODS = frozenset(
    ("getblocktemplate", "submitblock", "waitfornewblock", "getbestblockhash", "getmininginfo"))
MAX_REQUEST = 16 * 1024 * 1024      # a full 4 MB block as hex is 8 MB
MAX_UNSIZED_ANSWER = 64 * 1024 * 1024
UPSTREAM_TIMEOUT = 120              # a mainnet template or submitblock takes seconds
CLIENT_TIMEOUT = 60
MAX_CONNECTIONS = 4                 # one miner needs one or two at a time
QUIET = ("waitfornewblock", "getbestblockhash")  # asked every second or two: not logged when fine


def env(name, default=None):
    v = os.environ.get(name, default)
    if v is None:
        sys.exit(f"gbt-proxy: {name} is not set")
    return v


LISTEN = env("GBT_PROXY_LISTEN")
PORT = int(env("GBT_PROXY_PORT", "8335"))
ALLOW = [ipaddress.ip_network(a.strip(), strict=False) for a in env("GBT_PROXY_ALLOW").split(",") if a.strip()]
LOGIN_FILE = env("GBT_PROXY_LOGIN")
COOKIE_FILE = env("BITCOIN_COOKIE")
RPC_HOST, _, RPC_PORT = env("BITCOIN_RPC", "127.0.0.1:8332").rpartition(":")
RPC_PORT = int(RPC_PORT)

with open(LOGIN_FILE, "rb") as f:
    LOGIN = f.read().strip()
if b":" not in LOGIN or len(LOGIN) < 20:
    sys.exit("gbt-proxy: the login file must hold user:password")
EXPECTED_AUTH = b"Basic " + base64.b64encode(LOGIN)

slots = threading.BoundedSemaphore(MAX_CONNECTIONS)


def log(msg):
    print(msg, file=sys.stderr, flush=True)


def allowed(ip):
    try:
        a = ipaddress.ip_address(ip.split("%")[0])
    except ValueError:
        return False
    if a.version == 6 and a.ipv4_mapped:
        a = a.ipv4_mapped
    return any(a in n for n in ALLOW)


def cookie_auth():
    with open(COOKIE_FILE, "rb") as f:
        return "Basic " + base64.b64encode(f.read().strip()).decode()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    timeout = CLIENT_TIMEOUT
    server_version = "gbt-proxy/" + VERSION
    sys_version = ""

    def log_message(self, fmt, *args):  # the standard access log is replaced by log() below
        pass

    def reply(self, status, obj=None, close=True):
        body = json.dumps(obj).encode() if obj is not None else b""
        self.send_response(status)
        if status == 401:
            self.send_header("WWW-Authenticate", 'Basic realm="gbt-proxy"')
        if body:
            self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        if close:
            self.send_header("Connection", "close")
            self.close_connection = True
        self.end_headers()
        if body:
            self.wfile.write(body)

    def refuse(self, status, why):
        log(f"{self.client_address[0]}: refused ({status}): {why}")
        self.reply(status, {"result": None, "error": {"code": -32600, "message": why}, "id": None})

    def do_GET(self):
        self.refuse(405, "only JSON-RPC POST")

    do_PUT = do_DELETE = do_HEAD = do_PATCH = do_GET

    def do_POST(self):
        ip = self.client_address[0]
        if not allowed(ip):
            return self.refuse(403, "address not allowed")
        if not hmac.compare_digest(self.headers.get("Authorization", "").encode(), EXPECTED_AUTH):
            return self.refuse(401, "wrong login")
        try:
            n = int(self.headers.get("Content-Length", ""))
        except ValueError:
            return self.refuse(411, "Content-Length needed")
        if n < 0 or n > MAX_REQUEST:
            return self.refuse(413, "request too large")
        body = self.rfile.read(n)
        if len(body) != n:
            return self.refuse(400, "request cut short")
        try:
            req = json.loads(body)
        except ValueError:
            return self.refuse(400, "not JSON")
        if not isinstance(req, dict):
            return self.refuse(403, "batches are not passed on")
        method = req.get("method")
        if method not in ALLOWED_METHODS:
            return self.refuse(403, f"method not allowed: {str(method)[:40]}")
        if not slots.acquire(blocking=False):
            return self.refuse(503, "busy")
        try:
            self.forward(ip, method, body)
        finally:
            slots.release()

    def forward(self, ip, method, body):
        t0 = time.monotonic()
        try:
            auth = cookie_auth()
        except OSError as e:
            log(f"{ip}: {method}: cannot read the cookie ({e.strerror}): is bitcoind running?")
            return self.reply(502, {"result": None, "error": {"code": -1, "message": "node not running (no cookie)"}, "id": None})
        conn = http.client.HTTPConnection(RPC_HOST, RPC_PORT, timeout=UPSTREAM_TIMEOUT)
        try:
            conn.request("POST", "/", body=body, headers={
                "Authorization": auth, "Content-Type": "application/json", "Connection": "close"})
            r = conn.getresponse()
            length = r.getheader("Content-Length")
            self.send_response(r.status)
            self.send_header("Content-Type", r.getheader("Content-Type", "application/json"))
            sent = 0
            if length is not None:
                self.send_header("Content-Length", length)
                self.end_headers()
                while True:
                    chunk = r.read(65536)
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    sent += len(chunk)
                if sent != int(length):
                    self.close_connection = True
            else:  # no length from the node: read it all, then answer with one
                data = r.read(MAX_UNSIZED_ANSWER + 1)
                if len(data) > MAX_UNSIZED_ANSWER:
                    raise OSError("answer too large")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
                sent = len(data)
            ms = (time.monotonic() - t0) * 1000
            if r.status != 200 or method not in QUIET:
                log(f"{ip}: {method} -> {r.status}, {sent} bytes in {ms:.0f} ms")
        except (OSError, http.client.HTTPException) as e:
            log(f"{ip}: {method}: bitcoind did not answer ({e})")
            try:
                self.reply(502, {"result": None, "error": {"code": -1, "message": "node did not answer"}, "id": None})
            except OSError:
                self.close_connection = True
        finally:
            conn.close()


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 8
    allow_reuse_address = True


def main():
    srv = Server((LISTEN, PORT), Handler)
    log(f"gbt-proxy {VERSION} on {LISTEN}:{PORT} for {', '.join(map(str, ALLOW))} -> bitcoind {RPC_HOST}:{RPC_PORT}"
        f" (cookie {COOKIE_FILE}); calls passed on: {', '.join(sorted(ALLOWED_METHODS))}")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
