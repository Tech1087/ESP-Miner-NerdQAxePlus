#!/bin/bash
# install-gbt-proxy.sh: solo mining for the NerdQX from this node's Bitcoin Core with the cookie
# login (no rpcauth, Core's RPC stays on localhost). Mujina's IPC socket is not touched.
#
#   NerdQX --(miner login, 5 calls)--> gbt-proxy <LAN IP>:8335 --(cookie)--> bitcoind 127.0.0.1:8332
#
#   sudo MINER_IP=192.168.1.50 bash install-gbt-proxy.sh   install or update (keeps an existing miner login)
#   sudo bash install-gbt-proxy.sh --uninstall   remove it again
#
# It checks the proxy's SHA-256, removes the rpcauth/whitelist lines added for the direct setup
# from bitcoin.conf (backup kept), opens the port in ufw for the miner only, starts a hardened
# systemd service, tests it (allowed call, refused call, wrong login), rolls everything back if
# anything fails, and removes its temporary files.
set -euo pipefail

MINER_IP=${MINER_IP:-}
[ -n "$MINER_IP" ] || [ "${1:-}" = "--uninstall" ] || { echo "Set the miner's IP: sudo MINER_IP=192.168.1.50 bash $0"; exit 1; }
PROXY_PORT=${PROXY_PORT:-8335}
PROXY_SHA=962be8dfb4de6024ec582f1d2e93ef94d51d96fc83f8a74f6b96bafe4da88848
APP=/opt/gbt-proxy
ETC=/etc/gbt-proxy
UNIT=/etc/systemd/system/gbt-proxy.service

say() { printf '%s\n' "$*"; }
die() { say "ERROR: $*"; exit 1; }

[ "$(id -u)" = 0 ] || die "run it with sudo: sudo bash $0"
RUN_USER=${SUDO_USER:-}
[ -n "$RUN_USER" ] && [ "$RUN_USER" != root ] || die "run it with sudo from the user that runs bitcoind (e.g. mining), not as root"
RUN_GROUP=$(id -gn "$RUN_USER")
HOME_DIR=$(getent passwd "$RUN_USER" | cut -d: -f6)
CONF=${BITCOIN_CONF:-$HOME_DIR/.bitcoin/bitcoin.conf}
COOKIE=${BITCOIN_COOKIE:-$HOME_DIR/.bitcoin/.cookie}

ufw_active() { command -v ufw >/dev/null && ufw status 2>/dev/null | grep -q "^Status: active"; }

if [ "${1:-}" = "--uninstall" ]; then
    systemctl disable --now gbt-proxy.service 2>/dev/null || true
    rm -f "$UNIT"; systemctl daemon-reload
    rm -rf "$APP" "$ETC"
    if ufw_active; then
        while read -r n; do ufw --force delete "$n" >/dev/null; done < <(ufw status numbered | grep "gbt-proxy" | sed -E 's/^\[ *([0-9]+)\].*/\1/' | sort -rn)
    fi
    say "gbt-proxy removed. bitcoin.conf was not changed."
    exit 0
fi

command -v python3 >/dev/null || die "python3 is needed"
[ -r "$COOKIE" ] || die "no cookie at $COOKIE: is bitcoind running as $RUN_USER? (set BITCOIN_COOKIE=/path/.cookie if it lives elsewhere)"
LAN_IP=$(ip -4 route get "$MINER_IP" 2>/dev/null | sed -nE 's/.* src ([0-9.]+).*/\1/p' | head -1)
[ -n "$LAN_IP" ] || die "can't find this machine's address towards $MINER_IP"
RPC_PORT=8332
if [ -f "$CONF" ]; then
    p=$(sed -nE 's/^[[:space:]]*rpcport[[:space:]]*=[[:space:]]*([0-9]+).*/\1/p' "$CONF" | tail -1)
    [ -n "$p" ] && RPC_PORT=$p
fi
[ "$PROXY_PORT" != "$RPC_PORT" ] || die "PROXY_PORT must differ from bitcoind's RPC port $RPC_PORT"

TMP=$(mktemp -d)
NEW_INSTALL=1; [ -f "$UNIT" ] && NEW_INSTALL=0
CONF_CHANGED=0
UFW_ADDED=0
cleanup() { rm -rf "$TMP"; }
rollback() {
    say "Failed: undoing the changes."
    if [ "$NEW_INSTALL" = 1 ]; then
        systemctl disable --now gbt-proxy.service 2>/dev/null || true
        rm -f "$UNIT"; rm -rf "$APP" "$ETC"; systemctl daemon-reload || true
    fi
    if [ "$CONF_CHANGED" = 1 ]; then cp -p "$TMP/bitcoin.conf" "$CONF"; say "  bitcoin.conf restored"; fi
    if [ "$UFW_ADDED" = 1 ]; then ufw --force delete allow from "$MINER_IP" to any port "$PROXY_PORT" proto tcp >/dev/null || true; fi
    cleanup
    exit 1
}
trap rollback ERR

# ---- the proxy (checked by SHA-256 before it is installed)
cat > "$TMP/gbt_proxy.py" <<'EOF_PROXY'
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
EOF_PROXY
[ "$(sha256sum "$TMP/gbt_proxy.py" | cut -d' ' -f1)" = "$PROXY_SHA" ] || { say "ERROR: gbt_proxy.py checksum mismatch (damaged download?)"; false; }
python3 -m py_compile "$TMP/gbt_proxy.py"
install -d -m 0755 "$APP"
install -m 0755 -o root -g root "$TMP/gbt_proxy.py" "$APP/gbt_proxy.py"
rm -rf "$APP/__pycache__"

# ---- the miner's login (kept if it already exists, so the miner settings stay valid)
install -d -m 0750 -o root -g "$RUN_GROUP" "$ETC"
if [ ! -s "$ETC/miner-login" ]; then
    python3 -c 'import secrets; print("nerdqx:" + secrets.token_urlsafe(32))' > "$TMP/login"
    install -m 0640 -o root -g "$RUN_GROUP" "$TMP/login" "$ETC/miner-login"
fi
chown root:"$RUN_GROUP" "$ETC/miner-login"; chmod 0640 "$ETC/miner-login"

cat > "$ETC/gbt-proxy.env" <<EOF_ENV
GBT_PROXY_LISTEN=$LAN_IP
GBT_PROXY_PORT=$PROXY_PORT
GBT_PROXY_ALLOW=$MINER_IP,$LAN_IP,127.0.0.1
GBT_PROXY_LOGIN=$ETC/miner-login
BITCOIN_COOKIE=$COOKIE
BITCOIN_RPC=127.0.0.1:$RPC_PORT
EOF_ENV
chmod 0644 "$ETC/gbt-proxy.env"

cat > "$UNIT" <<EOF_UNIT
[Unit]
Description=gbt-proxy: NerdQX solo mining from Bitcoin Core with the cookie login
After=network-online.target
Wants=network-online.target

[Service]
User=$RUN_USER
Group=$RUN_GROUP
EnvironmentFile=$ETC/gbt-proxy.env
ExecStart=/usr/bin/python3 -I $APP/gbt_proxy.py
Restart=always
RestartSec=5
# only the miner, this machine and bitcoind's localhost RPC
IPAddressDeny=any
IPAddressAllow=localhost $MINER_IP $LAN_IP
RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX
NoNewPrivileges=yes
CapabilityBoundingSet=
AmbientCapabilities=
ProtectSystem=strict
ProtectHome=read-only
PrivateTmp=yes
PrivateDevices=yes
ProtectKernelTunables=yes
ProtectKernelModules=yes
ProtectKernelLogs=yes
ProtectControlGroups=yes
ProtectClock=yes
ProtectHostname=yes
ProtectProc=invisible
RestrictNamespaces=yes
RestrictRealtime=yes
RestrictSUIDSGID=yes
LockPersonality=yes
SystemCallArchitectures=native
SystemCallFilter=@system-service
UMask=0077
MemoryMax=512M
TasksMax=32

[Install]
WantedBy=multi-user.target
EOF_UNIT

# ---- bitcoin.conf: drop the lines of the direct rpcauth setup (Core goes back to cookie-only,
#      localhost-only RPC). Backup kept next to it. ipcbind and everything else stay.
if [ -f "$CONF" ]; then
    cp -p "$CONF" "$TMP/bitcoin.conf"
    python3 - "$CONF" "$LAN_IP" "$MINER_IP" <<'EOF_PY'
import sys
conf, lan, miner = sys.argv[1:]
drop_values = {"127.0.0.1", lan, miner}
out, removed = [], []
for line in open(conf):
    s = line.strip()
    key, _, val = s.partition("=")
    key = key.strip(); val = val.split("#")[0].strip()
    if (s.startswith("# RPC for the NerdQX")
            or (key in ("rpcbind", "rpcallowip") and val in drop_values)
            or (key == "rpcauth" and val.startswith("nerdqx:"))
            or (key == "rpcwhitelist" and val.startswith("nerdqx:"))
            or key == "rpcwhitelistdefault"):
        removed.append(s)
    else:
        out.append(line)
while out and out[-1].strip() == "":
    out.pop()
if removed:
    open(conf, "w").write("".join(out) + "\n")
    print("\n".join("  removed: " + r for r in removed))
EOF_PY
    if ! cmp -s "$CONF" "$TMP/bitcoin.conf"; then
        CONF_CHANGED=1
        cp -p "$TMP/bitcoin.conf" "$CONF.before-gbt-proxy"
        chown "$RUN_USER":"$RUN_GROUP" "$CONF.before-gbt-proxy"
        grep -q "^[[:space:]]*ipcbind" "$CONF" || { say "ERROR: ipcbind went missing from bitcoin.conf"; false; }
        say "bitcoin.conf: backup in $CONF.before-gbt-proxy"
    fi
fi

# ---- firewall: the proxy port for the miner only; the old direct RPC rule goes
if ufw_active; then
    ufw --force delete allow from "$MINER_IP" to any port "$RPC_PORT" proto tcp >/dev/null 2>&1 || true
    if ! ufw status | grep -q "^$PROXY_PORT/tcp .*ALLOW.*$MINER_IP"; then
        ufw allow from "$MINER_IP" to any port "$PROXY_PORT" proto tcp comment "gbt-proxy NerdQX" >/dev/null
        UFW_ADDED=1
    fi
fi

# ---- start and test
systemctl daemon-reload
systemctl enable gbt-proxy.service >/dev/null 2>&1
systemctl restart gbt-proxy.service
sleep 2
python3 - "$LAN_IP" "$PROXY_PORT" "$ETC/miner-login" <<'EOF_TEST' || { journalctl -u gbt-proxy -n 20 --no-pager; false; }
import base64, http.client, json, sys, time
ip, port, login_file = sys.argv[1], int(sys.argv[2]), sys.argv[3]
login = open(login_file).read().strip()
def call(method, login):
    for _ in range(10):
        try:
            c = http.client.HTTPConnection(ip, port, timeout=30)
            c.request("POST", "/", json.dumps({"method": method, "params": [], "id": 1}),
                      {"Authorization": "Basic " + base64.b64encode(login.encode()).decode(), "Content-Type": "application/json"})
            r = c.getresponse(); return r.status, r.read()
        except ConnectionRefusedError:
            time.sleep(1)
    return 0, b"no answer"
ok = True
st, d = call("getbestblockhash", login)
good = st == 200 and len(json.loads(d).get("result") or "") == 64
print(f"  test getbestblockhash through the proxy: {st} {'ok' if good else d[:120]}"); ok &= good
st, d = call("getblockchaininfo", login)
print(f"  test a call outside the five is refused: {st} {'ok' if st == 403 else 'NOT REFUSED'}"); ok &= st == 403
st, d = call("getbestblockhash", "nerdqx:wrong-login-0000000000")
print(f"  test a wrong login is refused: {st} {'ok' if st == 401 else 'NOT REFUSED'}"); ok &= st == 401
sys.exit(0 if ok else 1)
EOF_TEST

trap - ERR
cleanup
say ""
say "gbt-proxy is running (systemctl status gbt-proxy, journalctl -u gbt-proxy -f)."
say ""
say "NerdQX: Settings -> Pools -> Protocol: Bitcoin Core (solo)"
say "  Node address : $LAN_IP"
say "  RPC port     : $PROXY_PORT"
say "  Payout       : your BTC address"
say "  RPC login    : $(cat "$ETC/miner-login")"
say "Save, then restart the miner."
if [ "$CONF_CHANGED" = 1 ]; then
    say ""
    say "bitcoin.conf changed: restart bitcoind when it suits you (Mujina's IPC reconnects) so its RPC"
    say "goes back to localhost + cookie only. The proxy keeps working across the restart."
fi
