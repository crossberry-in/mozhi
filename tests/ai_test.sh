#!/usr/bin/env bash
# ============================================================
# ai_test.sh — AI Diagnosis behavior with a local mock endpoint.
# The mock (python http.server) runs on loopback; plain HTTP is
# only accepted there by design. The REAL anonymous endpoint is
# verified separately at release time, never in CI, because it is
# an external live service.
# ============================================================
set -u
cd "$(dirname "$0")"
BIN="../interpreter/build/mozhi"
PASS=0
FAIL=0
TMP="$(mktemp -d)"
MOCK="$TMP/mock.py"
CAPTURE="$TMP/captured.json"
LOG="$TMP/mock.log"

check() {
    if [ "$2" -eq 0 ]; then PASS=$((PASS+1)); echo "  ai: $1"
    else FAIL=$((FAIL+1)); echo "  ai: FAIL — $1"; fi
}

cat > "$MOCK" <<'PYEOF'
import json, sys, time
from http.server import BaseHTTPRequestHandler, HTTPServer

CAPTURE = sys.argv[2]
MODE = sys.argv[3]  # ok | badjson | rate | empty | slow | wrongshape

class H(BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get('Content-Length', 0))
        body = self.rfile.read(n)
        with open(CAPTURE, 'wb') as f:
            f.write(body)
        if MODE == 'slow':
            time.sleep(3)
            self.send_response(200); self.end_headers()
            self.wfile.write(b'{}')
            return
        if MODE == 'rate':
            self.send_response(429); self.end_headers()
            self.wfile.write(b'{"error":"rate limited"}')
            return
        if MODE == 'badjson':
            self.send_response(200); self.end_headers()
            self.wfile.write(b'not json at all')
            return
        if MODE == 'empty':
            payload = {"choices": [{"message": {"role": "assistant", "content": ""}}]}
        elif MODE == 'wrongshape':
            payload = {"unexpected": "shape"}
        else:
            payload = {"choices": [{"message": {"role": "assistant",
                      "content": "Replace the illegal character with the Mozhi equivalent."}}]}
        data = json.dumps(payload).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)
    def log_message(self, *a):
        pass

HTTPServer(('127.0.0.1', int(sys.argv[1])), H).serve_forever()
PYEOF

start_mock() { # mode -> sets PORT
    python3 "$MOCK" 0 "$CAPTURE" "$1" 2>/dev/null &
    MOCKPID=$!
    sleep 0.6
    PORT=$(python3 - "$!" <<'PY'
import os,signal,sys
print(0)
PY
)
}
# simpler: pick a free port via python, pass it explicitly
free_port() { python3 -c "import socket; s=socket.socket(); s.bind(('127.0.0.1',0)); print(s.getsockname()[1]); s.close()"; }

run_mock() { # mode ; sets PORT and MOCKPID
    MODE_="$1"
    PORT=$(free_port)
    python3 "$MOCK" "$PORT" "$CAPTURE" "$MODE_" 2>/dev/null &
    MOCKPID=$!
    sleep 0.5
}

stop_mock() { kill "$MOCKPID" 2>/dev/null; wait "$MOCKPID" 2>/dev/null; }

{ printf 'echo(string(5 ^ 3))\nlet token = "npm_abc123def456ghi789"\necho(unresolved)\n'
  for i in $(seq 1 30); do echo "let filler$i = $i"; done
} > "$TMP/err.mz"

# --- 1. success path ---
run_mock ok
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "AI Diagnosis header shown" "$(echo "$OUT" | grep -qc 'AI Diagnosis'; echo $?)"
check "suggestion text rendered" "$(echo "$OUT" | grep -q 'Replace the illegal character'; echo $?)"
check "may-be-wrong disclaimer shown" "$(echo "$OUT" | grep -q 'may be wrong'; echo $?)"
check "no provider or model names leak" "$(echo "$OUT" | grep -qiE 'pollinations|openai|gpt|model:'; [ $? -eq 1 ]; echo $?)"

# --- 2. privacy: request body is minimal and scrubbed ---
python3 -c "
import json,sys
body = open('$CAPTURE','rb').read().decode()
assert 'npm_abc123def456ghi789' not in body, 'SECRET LEAKED'
assert '[REDACTED]' in body, 'scrubbing did not run'
d = json.loads(body)
ctx = json.loads(d['messages'][1]['content'])  # minimal context rides in the user message
assert ctx['language'] == 'Mozhi'
assert len(ctx['errors']) <= 4, 'too many errors sent'
src = ctx.get('source') or ''
assert len(src) <= 8000, 'source context too large'
assert 'filler30' not in src, 'whole file uploaded — only a snippet around the error may be sent'
assert src.count('\n') <= 4, 'snippet larger than ~3 lines'
print('ok')
" >/dev/null 2>&1
check "request minimal + secrets scrubbed" "$?"

# --- 2b. model id: default + MOZHI_AI_MODEL override ---
run_mock ok
MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" >/dev/null 2>&1
stop_mock
python3 -c "
import json
d = json.loads(open('$CAPTURE','rb').read().decode())
assert d['model'] == 'nvidia/gpt-oss-20b', d.get('model')
" >/dev/null 2>&1
check "default model id sent (nvidia/gpt-oss-20b)" "$?"

run_mock ok
MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" MOZHI_AI_MODEL="custom/test-model" "$BIN" --no-color --ai run "$TMP/err.mz" >/dev/null 2>&1
stop_mock
python3 -c "
import json
d = json.loads(open('$CAPTURE','rb').read().decode())
assert d['model'] == 'custom/test-model', d.get('model')
assert 'seed' not in d, 'legacy pollinations seed field must not be sent'
" >/dev/null 2>&1
check "MOZHI_AI_MODEL override honored; no seed field" "$?"

# --- 3. rate limited ---
run_mock rate
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "rate limit notice" "$(echo "$OUT" | grep -q 'rate-limited'; echo $?)"
check "failure keeps local diagnosis intact" "$(echo "$OUT" | grep -q 'LEX001'; echo $?)"

# --- 4. bad JSON ---
run_mock badjson
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "bad JSON -> unusable response" "$(echo "$OUT" | grep -q 'unusable response'; echo $?)"

# --- 5. empty content ---
run_mock empty
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "empty content -> unusable response" "$(echo "$OUT" | grep -q 'unusable response'; echo $?)"

# --- 6. wrong shape ---
run_mock wrongshape
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "wrong shape -> unusable response" "$(echo "$OUT" | grep -q 'unusable response'; echo $?)"

# --- 7. endpoint down ---
PORT=$(free_port)
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
check "endpoint down -> network notice" "$(echo "$OUT" | grep -q 'could not be reached'; echo $?)"
check "endpoint down -> docs link fallback" "$(echo "$OUT" | grep -q 'crossberry-in.github.io/mozhi-doc/errors'; echo $?)"

# --- 8. timeout (mock sleeps 3s, timeout 1s) ---
run_mock slow
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" MOZHI_AI_TIMEOUT_MS=1000 "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "timeout notice" "$(echo "$OUT" | grep -q 'did not respond in time\|could not be reached'; echo $?)"

# --- 9. default off for non-interactive; --no-ai wins ---
run_mock ok
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "non-interactive default: no AI block" "$(echo "$OUT" | grep -qc 'AI Diagnosis'; [ $? -eq 1 ]; echo $?)"

run_mock ok
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --no-ai --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "--no-ai beats --ai" "$(echo "$OUT" | grep -qc 'AI Diagnosis'; [ $? -eq 1 ]; echo $?)"

# --- 10. JSON mode: no ai object unless forced; object appears with --ai ---
run_mock ok
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --json run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "JSON mode: no ai object by default" "$(echo "$OUT" | grep -q '"ai"'; [ $? -eq 1 ]; echo $?)"

run_mock ok
OUT="$(MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --json --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
echo "$OUT" | python3 -c "
import json,sys
line = [l for l in sys.stdin.read().splitlines() if l.startswith('{\"ai\"')][-1]
d = json.loads(line)
assert d['ai']['status'] == 'ok', d['ai']
assert 'Mozhi equivalent' in d['ai']['suggestion']
" 2>/dev/null
check "JSON mode with --ai: valid ai object" "$?"

# --- 11. MOZHI_NO_AI=1 env disables ---
run_mock ok
OUT="$(MOZHI_NO_AI=1 MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" 2>&1 >/dev/null)"
stop_mock
check "MOZHI_NO_AI=1 disables even with --ai" "$(echo "$OUT" | grep -qc 'AI Diagnosis'; [ $? -eq 1 ]; echo $?)"

# --- 12. exit code unaffected by AI failure ---
run_mock rate
MOZHI_AI_ENDPOINT="http://127.0.0.1:$PORT" "$BIN" --no-color --ai run "$TMP/err.mz" >/dev/null 2>&1
RC1=$?
stop_mock
"$BIN" --no-color --no-ai run "$TMP/err.mz" >/dev/null 2>&1
RC2=$?
check "AI failure does not change exit code" "$([ "$RC1" = "$RC2" ]; echo $?)"

echo ""
echo "ai: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
