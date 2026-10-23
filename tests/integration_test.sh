#!/usr/bin/env bash
# ============================================================
# Mozhi HTTP integration test
#
# Starts the example web app (examples/mozhi-web) on a test
# port, exercises every documented HTTP behavior with curl,
# and reports PASS/FAIL. Exit code 0 = all checks passed.
#
# Usage: tests/integration_test.sh [path-to-mozhi-binary]
# ============================================================
set -u

MOZHI_BIN="${1:-}"
if [ -z "$MOZHI_BIN" ]; then
    SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
    for CAND in "$SCRIPT_DIR/../interpreter/build/mozhi" "$SCRIPT_DIR/../../build/mozhi" "$(command -v mozhi || true)"; do
        if [ -n "$CAND" ] && [ -x "$CAND" ]; then MOZHI_BIN="$CAND"; break; fi
    done
fi
if [ -z "$MOZHI_BIN" ] || [ ! -x "$MOZHI_BIN" ]; then
    echo "integration: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi

PORT=8199
BASE="http://127.0.0.1:$PORT"
APP_DIR="$(cd "$(dirname "$0")/../examples/mozhi-web" && pwd)"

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

contains() { # contains <name> <needle> <haystack>
    case "$3" in
        *"$2"*) PASS=$((PASS + 1)) ;;
        *) FAIL=$((FAIL + 1)); echo "FAIL: $1 (missing [$2] in response)" ;;
    esac
}

cleanup() {
    [ -n "${SRV_PID:-}" ] && kill "$SRV_PID" 2>/dev/null
    rm -f "$TMPLOG" "$TMPBODY"
    rm -f "$APP_DIR/data/app.db" "$APP_DIR/data/app.db-wal" "$APP_DIR/data/app.db-shm"
}
trap cleanup EXIT

# defensive: clear state from any previous run
rm -f "$APP_DIR/data/app.db" "$APP_DIR/data/app.db-wal" "$APP_DIR/data/app.db-shm"
pkill -f 'mozhi serve' 2>/dev/null || true
sleep 0.3
TMPLOG="$(mktemp)"
TMPBODY="$(mktemp)"

cd "$APP_DIR"
MOZHI_PORT=$PORT MOZHI_HOST=127.0.0.1 "$MOZHI_BIN" serve > "$TMPLOG" 2>&1 &
SRV_PID=$!

# wait for the server
for i in $(seq 1 50); do
    if curl -s -o /dev/null "$BASE/api/health" 2>/dev/null; then break; fi
    sleep 0.1
done

# --- 1. HTML page (template render with layout) ---
BODY=$(curl -s "$BASE/")
check "GET / status" "200" "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/")"
contains "template renders title" "<h1>Mozhi Web</h1>" "$BODY"
contains "layout applied" "<!DOCTYPE html>" "$BODY"

# --- 2. health endpoint ---
HEALTH=$(curl -s "$BASE/api/health")
check "health status code" "200" "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/api/health")"
contains "health json" '"status":"ok"' "$HEALTH"

# --- 3. calculation endpoint ---
check "calc mul" '{"op":"mul","result":42}' \
    "$(curl -s -X POST -H 'Content-Type: application/json' -d '{"op":"mul","a":6,"b":7}' "$BASE/api/calculate")"
check "calc div by zero -> 422" "422" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"op":"div","a":1,"b":0}' "$BASE/api/calculate")"
check "calc missing field -> 400" "400" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"op":"add"}' "$BASE/api/calculate")"
check "calc unknown op -> 422" "422" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"op":"frob","a":1}' "$BASE/api/calculate")"
check "calc malformed json -> 500" "500" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X POST -d 'garbage' "$BASE/api/calculate")"

# --- 4. notes API (SQLite, parameterized) ---
check "create note" "201" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"title":"it works","body":"v"}' "$BASE/api/notes")"
NOTES=$(curl -s "$BASE/api/notes")
contains "note stored" '"title":"it works"' "$NOTES"
check "missing title -> 422" "422" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{}' "$BASE/api/notes")"
# SQL injection attempt must be stored literally, not executed
curl -s -X POST -H 'Content-Type: application/json' \
     -d '{"title":"Robert''); DROP TABLE notes;--"}' "$BASE/api/notes" > /dev/null
check "injection attempt did not destroy table" "200" \
    "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/api/notes")"

# --- 5. XSS escaping ---
curl -s -X POST -H 'Content-Type: application/json' \
     -d '{"title":"<script>alert(1)</script>"}' "$BASE/api/notes" > /dev/null
PAGE=$(curl -s "$BASE/")
if echo "$PAGE" | grep -q "<script>alert"; then
    FAIL=$((FAIL + 1)); echo "FAIL: XSS not escaped"
else
    PASS=$((PASS + 1))
fi
contains "script tag escaped" "&lt;script&gt;" "$PAGE"

# --- 6. static files ---
check "static css" "200" "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/style.css")"
check "static traversal blocked" "404" \
    "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/../mozhi.toml")"
check "static missing" "404" "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/nope.css")"

# --- 7. 404 handling ---
check "404 page" "404" "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/ghost")"
check "404 api json" "404" "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/api/nope")"
contains "custom 404 message" '"error":"not found"' "$(curl -s "$BASE/api/nope")"

# --- 8. route params + DELETE ---
check "delete existing" "200" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X DELETE "$BASE/api/notes/1")"
check "delete missing" "404" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X DELETE "$BASE/api/notes/9999")"

# --- 9. OPTIONS auto-allow ---
ALLOW=$(curl -s -X OPTIONS -D - -o /dev/null "$BASE/api/notes" 2>/dev/null | tr -d '\r' | grep -i '^Allow:' || true)
contains "OPTIONS allow header" "GET" "$ALLOW"

# --- 10. security headers via middleware ---
HDRS=$(curl -s -D - -o /dev/null "$BASE/")
contains "X-Content-Type-Options" "nosniff" "$HDRS"
contains "X-Frame-Options" "DENY" "$HDRS"

# --- 11. method not registered on path -> 404 (not crash) ---
check "PUT on unregistered path" "404" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X PUT "$BASE/api/health")"

# --- 12. oversized body -> 413 ---
python3 -c "import json,sys; sys.stdout.write(json.dumps({'op':'add','a':'x'*2000000}))" > "$TMPBODY"
check "oversized body 413" "413" \
    "$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' --data-binary @"$TMPBODY" "$BASE/api/calculate")"
rm -f "$TMPBODY"

echo
echo "integration: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
