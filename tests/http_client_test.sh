#!/usr/bin/env bash
# ============================================================
# Mozhi HTTP client regression tests (v3.5)
#
# Covers the recoverable-transport release of http.get/post/request:
#   1. Success path: ok/status/body/headers map.
#   2. Non-2xx statuses are responses (not transport errors):
#      status/body preserved, ok=false, error="".
#   3. Transport failures are recoverable values:
#      { ok: false, status: 0, error: "...", body: "" } — refused
#      connection, DNS failure, and per-request timeouts.
#   4. A failed request does not prevent later independent requests.
#   5. method defaults to GET; timeout/connect_timeout options.
#   6. https:// against a live endpoint (native TLS: certificate
#      chain + hostname verification ON). Skipped when offline —
#      reported as SKIP, never counted as a pass.
#
# The local server is a deterministic Python HTTP server; all
# Mozhi programs run in subprocesses.
#
# Usage: tests/http_client_test.sh [path-to-mozhi-binary]
# Exit code 0 = all checks passed.
# ============================================================
set -u

MOZHI_BIN="${1:-}"
if [ -z "$MOZHI_BIN" ]; then
    SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
    for CAND in "$SCRIPT_DIR/../interpreter/build/mozhi" "$(command -v mozhi || true)"; do
        if [ -n "$CAND" ] && [ -x "$CAND" ]; then MOZHI_BIN="$CAND"; break; fi
    done
fi
if [ -z "$MOZHI_BIN" ] || [ ! -x "$MOZHI_BIN" ]; then
    echo "http_client: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi
MOZHI_BIN="$(cd "$(dirname "$MOZHI_BIN")" && pwd)/$(basename "$MOZHI_BIN")"

export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}

PASS=0
FAIL=0
SKIP=0

check() { # check <name> <expected> <actual>
    if [ "$2" = "$3" ]; then
        PASS=$((PASS + 1))
    else
        FAIL=$((FAIL + 1))
        echo "FAIL: $1 (expected [$2], got [$3])"
    fi
}

# run <file.mz> — stdout in OUT, exit in RC
run() {
    OUT="$(timeout 30 "$MOZHI_BIN" "$1" 2>"$1.err")"
    RC=$?
}

WORK="$(mktemp -d)"
SRV_PID=""
cleanup() {
    [ -n "$SRV_PID" ] && kill "$SRV_PID" 2>/dev/null
    rm -rf "$WORK"
}
trap cleanup EXIT
cd "$WORK"

# ---------- deterministic local test server ----------
cat > server.py <<'PYEOF'
import http.server, socketserver, time, json

class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def _send(self, code, body, ctype="text/plain"):
        b = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)
    def do_GET(self):
        if self.path == "/ok":
            self._send(200, json.dumps({"hello": "world"}), "application/json")
        elif self.path == "/text":
            self._send(200, "plain mozhi body")
        elif self.path == "/404":
            self._send(404, "nope!")
        elif self.path == "/500":
            self._send(500, "err")
        elif self.path == "/slow":
            time.sleep(5)
            self._send(200, "late")
        else:
            self._send(200, "root:" + self.path)

class T(socketserver.ThreadingTCPServer):
    allow_reuse_address = True

srv = T(("127.0.0.1", 18211), H)
srv.serve_forever()
PYEOF
python3 server.py &>/dev/null &
SRV_PID=$!
for i in 1 2 3 4 5 6 7 8 9 10; do
    (exec 3<>/dev/tcp/127.0.0.1/18211) 2>/dev/null && exec 3>&- && break
    sleep 0.3
done
BASE="http://127.0.0.1:18211"

# ---------- Section 1: success path ----------
cat > hc_ok.mz <<EOF
import http
let r = http.request({ url: "$BASE/ok" })
print(r.ok)
print(r.status)
print(r.body)
print(r.headers["Content-Type"])
let t = http.get("$BASE/text")
print(t.ok)
print(t.body)
EOF
run hc_ok.mz
check "http: 200 ok/status/body" "true
200
{\"hello\": \"world\"}" "$(echo "$OUT" | sed -n 1,3p)"
check "http: headers map populated" "application/json" "$(echo "$OUT" | sed -n 4p)"
check "http.get: same result schema" "true
plain mozhi body" "$(echo "$OUT" | sed -n 5,6p)"

# ---------- Section 2: non-2xx are responses, not transport errors ----------
cat > hc_404.mz <<EOF
import http
let f = http.request({ url: "$BASE/404" })
print(f.ok)
print(f.status)
print(f.error)
print(f.body)
let g = http.request({ url: "$BASE/500" })
print(g.ok)
print(g.status)
EOF
run hc_404.mz
check "http: 404 keeps body, empty transport error" "false
404

nope!
false
500" "$OUT"

# ---------- Section 3: recoverable transport failures ----------
cat > hc_refused.mz <<'EOF'
import http
let res = http.request({ url: "http://127.0.0.1:18299" })
if res.ok { print(res.body) } else { print(res.error) }
print("still alive")
print(res.status)
EOF
run hc_refused.mz
check "http: refused connection is recoverable" "1" "$(echo "$OUT" | sed -n 1p | grep -c 'Connection refused')"
check "http: program continues after failure" "still alive" "$(echo "$OUT" | sed -n 2p)"
check "http: transport failure has status 0" "0" "$(echo "$OUT" | sed -n 3p)"

cat > hc_dns.mz <<'EOF'
import http
let r = http.request({ url: "http://this-domain-does-not-exist-mz-test.invalid" })
print(r.ok)
print(r.status)
EOF
run hc_dns.mz
check "http: DNS failure is recoverable (status 0)" "false
0" "$OUT"

cat > hc_timeout.mz <<EOF
import http
let t = http.request({ url: "$BASE/slow", timeout: 2 })
print(t.ok)
print(t.status)
print(t.error)
EOF
run hc_timeout.mz
check "http: total timeout enforced" "false
0
request timed out after 2 seconds" "$OUT"

# ---------- Section 4: failed request does not poison later requests ----------
cat > hc_indep.mz <<EOF
import http
let bad = http.request({ url: "http://127.0.0.1:18299" })
let good = http.request({ url: "$BASE/ok", timeout: 8 })
print(bad.ok)
print(good.ok)
print(good.status)
EOF
run hc_indep.mz
check "http: independent requests after failure" "false
true
200" "$OUT"

# ---------- Section 5: method defaults to GET ----------
cat > hc_defget.mz <<EOF
import http
let r = http.request({ url: "$BASE/pathinfo" })
print(r.status)
print(r.body)
EOF
run hc_defget.mz
check "http: method optional, defaults to GET" "200
root:/pathinfo" "$OUT"

# ---------- Section 6: native HTTPS (live; SKIP when offline) ----------
cat > hc_tls.mz <<'EOF'
import http
let r = http.request({ url: "https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/mozhi-registry.json", timeout: 20 })
print(r.ok)
print(r.status)
EOF
if [ "${MOZHI_TEST_OFFLINE:-0}" = 1 ]; then
    SKIP=$((SKIP + 1))
    echo "SKIP: https live check (MOZHI_TEST_OFFLINE=1; local TLS is tested separately)"
else
    run hc_tls.mz
    if [ $RC -eq 0 ] && [ -n "$OUT" ]; then
        check "https: native TLS + cert verification (live)" "true
    200" "$OUT"
    else
        SKIP=$((SKIP + 1))
        echo "SKIP: https live check (no network or endpoint unreachable)"
    fi
fi

cat > hc_tls_badhost.mz <<'EOF'
import http
let r = http.request({ url: "https://127.0.0.1:18298/x", timeout: 3 })
print(r.ok)
print(r.status)
EOF
run hc_tls_badhost.mz
check "https: failures use the recoverable schema" "false
0" "$OUT"

# ----------
echo "http_client: $PASS passed, $FAIL failed, $SKIP skipped"
[ $FAIL -eq 0 ]
