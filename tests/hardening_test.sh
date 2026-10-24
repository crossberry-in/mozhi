#!/usr/bin/env bash
# ============================================================
# Mozhi security hardening tests
#
# Regression tests for the v3.1 security fixes:
#   1. fs sandbox — ancestor symlink escape via non-existent
#      intermediate directories (mz_fs.c realpath walk).
#   2. HTTP server — header deadline, oversized header lines
#      and aggregate header size cap (mz_http.c recv_line).
#
# Usage: tests/hardening_test.sh [path-to-mozhi-binary]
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
    echo "hardening: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi
MOZHI_BIN="$(cd "$(dirname "$MOZHI_BIN")" && pwd)/$(basename "$MOZHI_BIN")"

# Sanitizer builds report known exit-time allocation retention as leaks,
# which would clobber real exit codes. Leak hygiene is tracked separately
# (see CHANGELOG); this script asserts functional security behavior.
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}

PASS=0
FAIL=0

check() { # check <name> <expected> <actual>
    if [ "$2" = "$3" ]; then
        PASS=$((PASS + 1))
    else
        FAIL=$((FAIL + 1))
        echo "FAIL: $1 (expected [$2], got [$3])"
    fi
}

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"; [ -n "${SRV_PID:-}" ] && kill "$SRV_PID" 2>/dev/null' EXIT

# ============================================================
# Section 1 — fs sandbox: ancestor symlink escape
#
# link/ is a symlink pointing OUTSIDE the sandbox. The attack
# path "link/escape/deep" has a non-existent immediate parent,
# which the old resolver trusted without canonicalization.
# ============================================================
echo "hardening: fs sandbox ancestor-symlink escape"

OUTSIDE="$WORK/outside"
mkdir -p "$OUTSIDE"
SANDBOX="$WORK/sandbox"
mkdir -p "$SANDBOX"
ln -s "$OUTSIDE" "$SANDBOX/link"

cat > "$SANDBOX/attack.mz" <<'EOF'
import fs
fs.mkdir("link/escape/deep")
echo("ATTACK-SUCCEEDED")
EOF

cat > "$SANDBOX/control.mz" <<'EOF'
import fs
fs.mkdir("safe/sub/deeper")
fs.write("safe/sub/deeper/f.txt", "ok")
echo("CONTROL-OK")
EOF

( cd "$SANDBOX" && timeout 30 "$MOZHI_BIN" attack.mz ) > "$WORK/attack.log" 2>&1
check "mkdir through symlinked ancestor rejected" "1" "$?"

if grep -q 'escapes sandbox root' "$WORK/attack.log"; then
    PASS=$((PASS + 1))
else
    FAIL=$((FAIL + 1))
    echo "FAIL: rejection names sandbox escape (log: $(cat "$WORK/attack.log" | head -2))"
fi
check "nothing created outside sandbox" "" "$(ls "$OUTSIDE" 2>/dev/null)"

cat > "$SANDBOX/attack2.mz" <<'EOF'
import fs
fs.write("link/escape/file.txt", "pwned")
echo("ATTACK-SUCCEEDED")
EOF
( cd "$SANDBOX" && timeout 30 "$MOZHI_BIN" attack2.mz ) > "$WORK/attack2.log" 2>&1
check "write through symlinked ancestor rejected" "1" "$?"
check "no file written outside sandbox" "" "$(ls "$OUTSIDE" 2>/dev/null)"

# control: legitimate nested creation inside the sandbox still works
( cd "$SANDBOX" && timeout 30 "$MOZHI_BIN" control.mz ) > "$WORK/control.log" 2>&1
check "legitimate nested mkdir/write still works" "0" "$?"
grep -q 'CONTROL-OK' "$WORK/control.log" && PASS=$((PASS + 1)) || {
    FAIL=$((FAIL + 1)); echo "FAIL: control run did not complete"; }

# ============================================================
# Section 2 — HTTP server header hardening
# ============================================================
echo "hardening: HTTP header limits"

PORT=8231
APP="$WORK/http"
mkdir -p "$APP"

cat > "$APP/srv.mz" <<'EOF'
import web

let app = web.create({
    read_timeout: 2,
    body_limit: 65536,
    log: false
})

app.get("/", fn(req, res) {
    return res.text("hello-hardening")
})

let host = env("MOZHI_HOST")
let port = env("MOZHI_PORT")
if host == null { host = "127.0.0.1" }
if port == null { port = 8231 }
app.listen(host, int(port))
EOF

( cd "$APP" && MOZHI_HOST=127.0.0.1 MOZHI_PORT=$PORT "$MOZHI_BIN" srv.mz > "$WORK/srv.log" 2>&1 ) &
SRV_PID=$!

BASE="http://127.0.0.1:$PORT"
READY=0
for i in $(seq 1 50); do
    if curl -s -o /dev/null "$BASE/" 2>/dev/null; then READY=1; break; fi
    sleep 0.1
done
check "test server starts" "1" "$READY"

# H1: header deadline — dribble a partial header; server must close
# the connection near read_timeout (2s) instead of waiting forever.
RESULT=$(python3 - "$PORT" <<'PYEOF'
import socket, sys, time
port = int(sys.argv[1])
s = socket.create_connection(("127.0.0.1", port), timeout=30)
s.setblocking(False)
s.sendall(b"GET / HTTP/1.1\r\nHost: t\r\n")
start = time.time()
response = b""
first_at = None
try:
    for i in range(12):              # dribble far beyond the 2s deadline
        # watch for an early rejection while we are still dribbling
        try:
            chunk = s.recv(4096)
            if chunk:
                response = chunk
                first_at = time.time() - start
                break
            elif i >= 2:             # EOF after >1s of dribbling = close
                response = b"CLOSED"
                first_at = time.time() - start
                break
        except BlockingIOError:
            pass
        s.sendall(b"X-Drip: a\r\n")
        time.sleep(0.5)
except OSError:
    pass
if first_at is None:
    # only finished after the full dribble: read whatever came back
    s.setblocking(True)
    try:
        s.sendall(b"\r\n")
    except OSError:
        pass
    try:
        response = s.recv(4096)
    except OSError:
        response = b""
    first_at = time.time() - start
s.close()
if response.startswith(b"HTTP/1.1 200"):
    print(f"FAIL 200-after-{first_at:.1f}s")
elif first_at > 5.0:
    # rejection came only after the whole 6s dribble: the header
    # deadline was not enforced
    print(f"LATE {response[:32]!r} at {first_at:.1f}s")
else:
    print(f"REJECTED at {first_at:.1f}s ({response[:32]!r})")
PYEOF
)
case "$RESULT" in
    REJECTED*) PASS=$((PASS + 1)); echo "  deadline: $RESULT" ;;
    *) FAIL=$((FAIL + 1)); echo "FAIL: slow header dribble got [$RESULT]" ;;
esac

# H2: oversized single header line (9 KB > 8191-byte line buffer)
RESULT=$(python3 - "$PORT" <<'PYEOF'
import socket, sys
port = int(sys.argv[1])
s = socket.create_connection(("127.0.0.1", port), timeout=15)
s.sendall(b"GET / HTTP/1.1\r\nHost: t\r\n")
s.sendall(b"X-Pad: " + b"A" * 9000 + b"\r\n\r\n")
try:
    data = s.recv(4096)
except OSError:
    data = b""
s.close()
print("HTTP200" if data.startswith(b"HTTP/1.1 200") else "REJECTED")
PYEOF
)
check "oversized header line rejected" "REJECTED" "$RESULT"

# H3: aggregate headers above the 64 KiB cap while every single
# line stays under the line limit (90 x 800 B = 72 KB).
RESULT=$(python3 - "$PORT" <<'PYEOF'
import socket, sys
port = int(sys.argv[1])
s = socket.create_connection(("127.0.0.1", port), timeout=15)
s.sendall(b"GET / HTTP/1.1\r\nHost: t\r\n")
for i in range(90):
    s.sendall(b"X-H%03d: " % i + b"B" * 792 + b"\r\n")
s.sendall(b"\r\n")
try:
    data = s.recv(4096)
except OSError:
    data = b""
s.close()
print("HTTP200" if data.startswith(b"HTTP/1.1 200") else "REJECTED")
PYEOF
)
check "aggregate header flood rejected" "REJECTED" "$RESULT"

# H4: server still serves normal traffic after the attacks
check "server alive after attacks" "200" "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/")"
check "correct body after attacks" "hello-hardening" "$(curl -s "$BASE/")"

echo "hardening: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
