#!/usr/bin/env bash
# Mozhi app platform (`mz app ...`) end-to-end tests.
#
# Fully offline: everything runs in a sandboxed HOME with the locally
# built interpreter. Covers the full lifecycle:
#   scaffold -> check -> unit test -> build .pkg -> install -> list
#   -> open (server up, window HTML, taps mutate state, icon served)
#   -> home screen -> uninstall
#
# Requires: node >= 22, a built interpreter (make -C interpreter), curl.
#
# Run from anywhere:  bash tests/app_test.sh

set -u
cd "$(dirname "$0")/.."
ROOT=$(pwd)
BIN="$ROOT/interpreter/build/mozhi"
LAUNCH="$ROOT/npm/bin/mozhi.js"

if ! command -v node >/dev/null 2>&1; then
  echo "app: node not found — skipping app platform tests"
  exit 0
fi
if [ ! -x "$BIN" ]; then
  echo "app: interpreter not built — run make -C interpreter first" >&2
  exit 1
fi

PASS=0
FAIL=0
SBX=$(mktemp -d /tmp/mozhi-app-test.XXXXXX)
APP_PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')

cleanup() {
  [ -n "${OPEN_PID:-}" ] && kill "$OPEN_PID" 2>/dev/null
  rm -rf "$SBX"
}
trap cleanup EXIT

export HOME="$SBX/home"
export MOZHI_BIN="$BIN"
mkdir -p "$HOME"
cd "$SBX"

mz() { node "$LAUNCH" "$@"; }

ok()   { PASS=$((PASS+1)); echo "  app: $1"; }
bad()  { FAIL=$((FAIL+1)); echo "  app: FAIL — $1"; }

check() {
  local desc="$1" want="$2"; shift 2
  local rc
  "$@" >/dev/null 2>&1
  rc=$?
  if [ "$rc" = "$want" ]; then ok "$desc"; else bad "$desc (rc=$rc want=$want)"; fi
}

assert_out() {
  local desc="$1" pattern="$2"; shift 2
  local outv rc
  outv=$("$@" 2>&1)
  rc=$?
  if printf '%s' "$outv" | grep -qE "$pattern"; then
    ok "$desc"
  else
    bad "$desc — pattern not found in output (rc=$rc): $pattern"
    printf '%s\n' "$outv" | sed 's/^/    | /' | head -8
  fi
}

# ---------------------------------------------------------------
# 1. scaffold + check + unit tests
# ---------------------------------------------------------------
assert_out "app new scaffolds the project" \
  "created app" mz app new counter-app --id in.crossberry.counter --label Counter
check "scaffold dir exists" 0 test -f counter-app/mozhi.toml
check "icon asset exists"   0 test -f counter-app/public/icon.png
assert_out "app check validates structure" \
  "app structure OK" mz app check counter-app
check "unit tests pass" 0 "$BIN" test counter-app

# ---------------------------------------------------------------
# 2. build the release .pkg
# ---------------------------------------------------------------
assert_out "app build produces the .pkg" \
  "counter-app-0.1.0.pkg" mz app build counter-app
check "dist artifact exists" 0 test -f counter-app/dist/counter-app-0.1.0.pkg

# bind the app to a free port for the open test (manifest + entry must agree)
sed -i "s/^port = .*/port = $APP_PORT/" counter-app/mozhi.toml
sed -i "s/app.listen(\"127.0.0.1\", [0-9]*)/app.listen(\"127.0.0.1\", $APP_PORT)/" counter-app/main.mz

# a broken app must fail the build (missing entry declared in manifest)
mkdir -p broken-app
printf '[project]\nname = "broken-app"\nversion = "0.1.0"\nentry = "missing.mz"\n\n[app]\nid = "app.broken"\nicon = "public/icon.png"\n' > broken-app/mozhi.toml
cp counter-app/public/icon.png broken-app/ 2>/dev/null || true
mkdir -p broken-app/public && cp counter-app/public/icon.png broken-app/public/
check "build rejects a broken app" 1 mz app build broken-app

# ---------------------------------------------------------------
# 3. install (from .pkg and from directory) + list
# ---------------------------------------------------------------
assert_out "app install registers the launcher entry" \
  "installed counter-app" mz app install counter-app/dist/counter-app-0.1.0.pkg
check "installed dir exists" 0 test -d "$HOME/.mozhi/apps/in.crossberry.counter"
assert_out "app list shows the app" \
  "in.crossberry.counter" mz app list
# reinstall over an existing install (upgrade path) must succeed
check "reinstall over existing app" 0 mz app install counter-app
# installing garbage must fail
printf 'not a zip' > garbage.pkg
check "install rejects corrupt .pkg" 1 mz app install garbage.pkg

# ---------------------------------------------------------------
# 4. open: the app serves its full window
# ---------------------------------------------------------------
OPEN_PID=""
mz app open in.crossberry.counter --no-open > "$SBX/open.log" 2>&1 &
OPEN_PID=$!

WINDOW_OK=1
for i in $(seq 1 40); do
  if curl -sf "http://127.0.0.1:$APP_PORT/" >/dev/null 2>&1; then WINDOW_OK=0; break; fi
  sleep 0.25
done
if [ "$WINDOW_OK" = "0" ]; then
  ok "app open serves the full window"
else
  bad "app open did not serve a window on port $APP_PORT"
  sed 's/^/    | /' "$SBX/open.log" | head -8
fi

# the app must listen on the port from mozhi.toml ([server] port)
assert_out "window HTML carries the app label" "<title>Counter</title>" \
  curl -sf "http://127.0.0.1:$APP_PORT/"
assert_out "window renders the counter state" 'id="count"' \
  curl -sf "http://127.0.0.1:$APP_PORT/"
assert_out "tap endpoint mutates app state" '"count":1' \
  curl -sf -X POST "http://127.0.0.1:$APP_PORT/api/tap"
assert_out "icon is served as PNG" "image/png" \
  curl -sf -o /dev/null -w '%{content_type}' "http://127.0.0.1:$APP_PORT/icon.png"

kill "$OPEN_PID" 2>/dev/null
wait "$OPEN_PID" 2>/dev/null
OPEN_PID=""

# ---------------------------------------------------------------
# 5. home screen + uninstall
# ---------------------------------------------------------------
assert_out "app home renders the launcher screen" "Mozhi Home" \
  mz app home --no-prompt
assert_out "app uninstall removes the launcher entry" \
  "removed:" mz app uninstall in.crossberry.counter
check "installed dir is gone" 1 test -d "$HOME/.mozhi/apps/in.crossberry.counter"
assert_out "list is empty after uninstall" \
  "no apps installed" mz app list

# ---------------------------------------------------------------
echo ""
echo "app: $PASS passed, $FAIL failed"
[ "$FAIL" = "0" ]
