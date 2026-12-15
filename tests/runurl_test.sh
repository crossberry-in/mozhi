#!/usr/bin/env bash
# `mz run <url>` end-to-end tests (launcher level).
#
# A stub interpreter (MOZHI_BIN) records what it receives, so the tests
# verify the download → temp-file → passthrough contract without a built
# interpreter:
#   - large file (24 MiB, > the old 16 MiB MZX budget) streams fully with
#     constant memory and lands byte-exact
#   - trailing script args pass through
#   - temp copies are cleaned up after the run
#   - HTTP errors (RUN2002), network errors (RUN2001), usage (RUN1001)
#   - local-file runs keep the interpreter passthrough (MOZHI_BIN honored)
#
# Run:  bash tests/runurl_test.sh

set -u
cd "$(dirname "$0")/.."
ROOT=$(pwd)
LAUNCH="$ROOT/npm/bin/mozhi.js"

PASS=0
FAIL=0
SBX=$(mktemp -d /tmp/mozhi-runcheck.XXXXXX)
PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')

cleanup() {
  [ -n "${SRV_PID:-}" ] && kill "$SRV_PID" 2>/dev/null
  rm -rf "$SBX"
}
trap cleanup EXIT

ok()  { PASS=$((PASS+1)); echo "  run: $1"; }
bad() { FAIL=$((FAIL+1)); echo "  run: FAIL — $1"; }

mz() { HOME="$SBX/home" node "$LAUNCH" "$@"; }

# stub interpreter: log argv + the size of any file argument
cat > "$SBX/stub.sh" <<'EOF'
#!/usr/bin/env bash
echo "argv: $*" >> "$STUB_LOG"
for a in "$@"; do
  if [ -f "$a" ]; then
    echo "file: $a $(stat -c%s "$a") sha:$(sha256sum "$a" | cut -d' ' -f1)" >> "$STUB_LOG"
  fi
done
exit 0
EOF
chmod +x "$SBX/stub.sh"
export MOZHI_BIN="$SBX/stub.sh"
export STUB_LOG="$SBX/stub.log"
export HOME="$SBX/home"

# 24 MiB file served in chunks by a tiny python server
python3 - "$PORT" "$SBX" <<'PY' &
import http.server, socketserver, sys, os

port, sbx = int(sys.argv[1]), sys.argv[2]
big = os.path.join(sbx, "big.mzx")
with open(big, "wb") as f:
    chunk = bytes(range(256)) * 4096  # 1 MiB pattern
    for _ in range(24):
        f.write(chunk)
size = os.path.getsize(big)

class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path.startswith("/big.mzx"):
            with open(big, "rb") as f:
                self.send_response(200)
                self.send_header("Content-Length", str(size))
                self.send_header("Content-Type", "application/octet-stream")
                self.end_headers()
                while True:
                    data = f.read(1024 * 64)
                    if not data: break
                    self.wfile.write(data)
        elif self.path.startswith("/404"):
            self.send_response(404); self.send_header("Content-Length", "0"); self.end_headers()
        else:
            self.send_response(404); self.send_header("Content-Length", "0"); self.end_headers()

socketserver.ThreadingTCPServer.allow_reuse_address = True
socketserver.ThreadingTCPServer(("127.0.0.1", port), H).serve_forever()
PY
SRV_PID=$!
sleep 0.3

EXPECT_SIZE=$(stat -c%s "$SBX/big.mzx")
EXPECT_SHA=$(sha256sum "$SBX/big.mzx" | cut -d' ' -f1)

echo "— success —"
rm -f "$STUB_LOG"
out=$(mz run "http://127.0.0.1:$PORT/big.mzx" --script-arg value 2>&1)
rc=$?
if [ "$rc" = "0" ]; then ok "remote run exits 0"; else bad "remote run rc=$rc: $(echo "$out" | head -2 | tr '\n' '|')"; fi
if echo "$out" | grep -qF "downloaded 24.00 MiB"; then ok "24 MiB downloaded"; else bad "download size line missing: $(echo "$out" | grep downloaded)"; fi
line=$(grep "^file:" "$STUB_LOG" 2>/dev/null | head -1)
if echo "$line" | grep -qF " $EXPECT_SIZE " && echo "$line" | grep -qF "sha:$EXPECT_SHA"; then
  ok "interpreter received byte-exact 24 MiB file"
else
  bad "stub got wrong file: $line"
fi
grep -qF "argv:" "$STUB_LOG" && grep -qF -- "--script-arg value" "$STUB_LOG" && ok "trailing script args passed through" || bad "script args lost"
leftovers=$(ls /tmp/mozhi-run-* 2>/dev/null | wc -l)
[ "$leftovers" = "0" ] && ok "temp copies cleaned up" || bad "temp dirs left behind: $leftovers"

echo "— errors —"
out=$(mz run "http://127.0.0.1:$PORT/404.mzx" 2>&1); rc=$?
if [ "$rc" = "1" ] && echo "$out" | grep -qF "RUN2002"; then ok "HTTP 404 -> RUN2002"; else bad "404 handling rc=$rc: $(echo "$out" | head -2 | tr '\n' '|')"; fi

out=$(mz run "http://127.0.0.1:1/x.mz" 2>&1); rc=$?
if [ "$rc" = "1" ] && echo "$out" | grep -qF "RUN2001"; then ok "connection refused -> RUN2001"; else bad "refused handling rc=$rc: $(echo "$out" | head -2 | tr '\n' '|')"; fi

# module-level usage guard (the launcher only intercepts http(s) URLs)
out=$(node -e "require('$ROOT/npm/lib/runurl.js').run([]).then(c=>process.exit(c))" 2>&1); rc=$?
if [ "$rc" = "1" ] && echo "$out" | grep -qF "RUN1001"; then ok "missing URL -> RUN1001 usage"; else bad "usage handling rc=$rc"; fi

echo "— local passthrough unchanged —"
echo 'echo("hi")' > "$SBX/local.mz"
out=$(mz run "$SBX/local.mz" 2>&1); rc=$?
if [ "$rc" = "0" ] && grep -qF "run $SBX/local.mz" "$STUB_LOG"; then
  ok "local file run keeps interpreter passthrough"
else
  bad "local passthrough rc=$rc: $(echo "$out" | head -2 | tr '\n' '|')"
fi

echo ""
echo "run: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
