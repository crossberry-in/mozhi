#!/usr/bin/env bash
# Registry manager (`mz i rg`) end-to-end tests.
#
# Covers the five required categories:
#   1. success            add / list / search / install / uninstall / remove
#   2. failure            usage errors, unknown names, duplicates, unsafe removal
#   3. corrupted metadata invalid JSON, missing packages array, bad entries, duplicates
#   4. network errors     unreachable hosts, failed updates, offline cache fallback
#   5. private repos      token-gated mock GitHub; token never persisted or printed
#
# Fully offline: GitHub raw/API traffic goes to tests/rg_mock_server.py;
# everything else uses local fixture directories. No interpreter needed —
# the registry manager and installs run entirely in the Node launcher.
#
# Run:  bash tests/rg_test.sh

set -u
cd "$(dirname "$0")/.."
ROOT=$(pwd)
LAUNCH="$ROOT/npm/bin/mozhi.js"

PASS=0
FAIL=0
SBX=$(mktemp -d /tmp/mozhi-rg-test.XXXXXX)
PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')

cleanup() {
  [ -n "${SRV_PID:-}" ] && kill "$SRV_PID" 2>/dev/null
  rm -rf "$SBX"
}
trap cleanup EXIT

ok()  { PASS=$((PASS+1)); echo "  rg: $1"; }
bad() { FAIL=$((FAIL+1)); echo "  rg: FAIL — $1"; }

# mz [EXTRA_ENV=1] cmd... — token env vars are stripped so tests are
# deterministic regardless of the caller's environment.
mz() {
  env -u GITHUB_TOKEN -u GH_TOKEN -u MOZHI_GH_TOKEN \
    HOME="$SBX/home" node "$LAUNCH" "$@"
}

# expect <desc> <expected_rc> <expected-substring> <cmd...>
expect() {
  local desc="$1" want_rc="$2" want_sub="$3"; shift 3
  local out rc
  out=$(mz "$@" 2>&1)
  rc=$?
  if [ "$rc" != "$want_rc" ]; then
    bad "$desc (rc=$rc want=$want_rc)"; echo "    output: $(echo "$out" | head -3 | tr '\n' '|')"; return 1
  fi
  if [ -n "$want_sub" ] && ! echo "$out" | grep -qF -- "$want_sub"; then
    bad "$desc (missing '$want_sub')"; echo "    output: $(echo "$out" | head -3 | tr '\n' '|')"; return 1
  fi
  ok "$desc"
}

CFG="$SBX/home/.mozhi/registries.json"
FIX="$SBX/fixture-registry"

# local fixture registry (kind=local): same shape as the GitHub one
mkdir -p "$FIX/pkgs"
cat > "$FIX/mozhi-registry.json" <<'JSON'
{
  "registry": "mzpkg",
  "version": "1.0.0",
  "packages": [
    { "name": "Random", "version": "1.0.0", "description": "demo random helpers",
      "source": "pkgs/random.mz" },
    { "name": "hello", "version": "1.0.0", "description": "demo relative package",
      "source": "pkgs/hello.mz", "import_as": "hello" }
  ]
}
JSON
printf '# random demo pkg\nfn version() {\n    return "1.0.0"\n}\n' > "$FIX/pkgs/random.mz"
printf '# hello demo pkg\nfn version() {\n    return "1.0.0"\n}\n' > "$FIX/pkgs/hello.mz"

# separate (empty) default registry so added-registries are actually exercised
DEFAULT_FIX="$SBX/fixture-default"
mkdir -p "$DEFAULT_FIX"
echo '{ "registry": "default", "version": "1.0.0", "packages": [] }' > "$DEFAULT_FIX/mozhi-registry.json"

mkdir -p "$SBX/fixture-corrupt" "$SBX/fixture-schema" "$SBX/fixture-dup"
echo '{"registry": "bad", "packages": [ {"name": "x", ' > "$SBX/fixture-corrupt/mozhi-registry.json"
echo '{"registry": "bad", "stuff": []}' > "$SBX/fixture-schema/mozhi-registry.json"
cat > "$SBX/fixture-dup/mozhi-registry.json" <<'JSON'
{ "registry": "bad", "packages": [
  { "name": "dup", "version": "1.0.0", "source": "pkgs/a.mz" },
  { "name": "dup", "version": "2.0.0", "source": "pkgs/b.mz" } ] }
JSON

python3 "$ROOT/tests/rg_mock_server.py" "$PORT" &
SRV_PID=$!
sleep 0.3
export MOZHI_GH_RAW="http://127.0.0.1:$PORT/raw"
export MOZHI_GH_API="http://127.0.0.1:$PORT/api"
# keep the default registry local (and separate from the fixture) so tests
# stay offline and the multi-registry path is really exercised
export MOZHI_REGISTRY_URL="file://$DEFAULT_FIX/mozhi-registry.json"

echo "— 1. success —"
expect "bare mz i rg shows help + registries" 0 "configured registries" i rg
expect "mz i rg add <local-dir>" 0 "registry added: fixture-registry" i rg add "$FIX"
expect "mz i rg list shows it" 0 "fixture-registry" i rg list
expect "mz rg list alias works" 0 "fixture-registry" rg list
# the alias form on a second source directory (same-source dup would be RG1002)
cp -r "$FIX" "$SBX/fixture-alias"
expect "mz add rg alias form works" 0 "registry added: mzpkg2" add rg "$SBX/fixture-alias" --name mzpkg2
expect "cross-registry search finds Random" 0 "Random" i rg search Random
expect "install Random from registry-relative source" 0 "installed: Random" install Random
if [ -s "$SBX/home/.mozhi/libs/Random.mz" ]; then ok "Random.mz landed in libs"; else bad "Random.mz missing"; fi
expect "uninstall Random" 0 "removed" uninstall Random
expect "install hello (import_as name)" 0 "installed: hello" install hello
expect "uninstall hello" 0 "removed" uninstall hello
expect "rg remove (no installed pkgs left)" 0 "registry removed" i rg remove mzpkg2

echo "— 2. failure —"
expect "rg add without spec -> RG1001" 1 "RG1001" i rg add
expect "rg add bad spec -> RG1001" 1 "RG1001" i rg add "not a spec!"
expect "rg remove unknown -> RG1003" 1 "RG1003" i rg remove nope
expect "rg update unknown -> RG1003" 1 "RG1003" i rg update nope
expect "rg search without query -> RG1001" 1 "RG1001" i rg search
expect "rg unknown subcommand -> RG1001" 1 "RG1001" i rg frobnicate
expect "rg add duplicate name -> RG1002" 1 "RG1002" i rg add "$FIX" --name fixture-registry

# unsafe-removal check: install then try to remove the registry
mz i rg add "$FIX" >/dev/null 2>&1
mz install Random >/dev/null 2>&1
expect "remove registry with installed pkg -> RG4001" 1 "RG4001" i rg remove fixture-registry
expect "--force overrides the safety check" 0 "registry removed" i rg remove fixture-registry --force
mz uninstall Random >/dev/null 2>&1

echo "— 3. corrupted metadata —"
expect "invalid JSON manifest -> RG2002" 1 "RG2002" i rg add "$SBX/fixture-corrupt"
if grep -q "fixture-corrupt" "$CFG" 2>/dev/null; then bad "corrupt registry was persisted"; else ok "corrupt registry not persisted"; fi
expect "manifest without packages array -> RG2003" 1 "RG2003" i rg add "$SBX/fixture-schema"
expect "duplicate package names -> RG2003" 1 "RG2003" i rg add "$SBX/fixture-dup"

echo "— 4. network errors —"
expect "connection refused -> RG2001" 1 "RG2001" i rg add "http://127.0.0.1:1/" --name deadreg
expect "URL registry with dead manifest -> RG2004" 1 "RG2004" i rg add "http://127.0.0.1:$PORT/url/dead"

# offline cache fallback: add via the mock, break the URL in config,
# search must still find packages through the cached copy
mz i rg add "http://127.0.0.1:$PORT/url" --name urldemo >/dev/null 2>&1
sed -i "s|http://127.0.0.1:$PORT/url|http://127.0.0.1:1/urldemo|" "$CFG"
out=$(mz i rg search urlpkg 2>&1)
if echo "$out" | grep -qF "urlpkg" && echo "$out" | grep -qF "(cache)"; then
  ok "offline search falls back to cached metadata"
else
  bad "offline cache fallback"; echo "    output: $(echo "$out" | head -4 | tr '\n' '|')"
fi
out=$(mz i rg update 2>&1); rc=$?
if [ "$rc" = "1" ] && echo "$out" | grep -qF "failed:  urldemo"; then
  ok "update reports failed registry and exits 1"
else
  bad "update failure reporting"; echo "    output: $(echo "$out" | head -4 | tr '\n' '|')"
fi

echo "— 5. private repositories —"
expect "private add without token -> RG3001 + remediation" 1 "GITHUB_TOKEN" i rg add priv/mzpkg

# with token -> success, and the token must never be persisted or printed
out=$(env -u GH_TOKEN -u MOZHI_GH_TOKEN GITHUB_TOKEN=goodtoken HOME="$SBX/home" node "$LAUNCH" i rg add priv/mzpkg 2>&1)
rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "registry added: mzpkg"; then
  ok "private registry added with token"
else
  bad "private registry add with token"; echo "    output: $(echo "$out" | head -3 | tr '\n' '|')"
fi
if echo "$out" | grep -qF "goodtoken"; then bad "token leaked to output"; else ok "token never printed"; fi
if [ -f "$CFG" ] && grep -qF "goodtoken" "$CFG"; then bad "token leaked into config file"; else ok "token never persisted"; fi

# private relative-package install works through the token-gated mock
out=$(env -u GH_TOKEN -u MOZHI_GH_TOKEN GITHUB_TOKEN=goodtoken HOME="$SBX/home" node "$LAUNCH" install hello 2>&1)
rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "installed: hello"; then
  ok "private registry-relative install works"
else
  bad "private registry-relative install"; echo "    output: $(echo "$out" | head -3 | tr '\n' '|')"
fi
if echo "$out" | grep -qF "goodtoken"; then bad "token leaked during install"; else ok "token never printed during install"; fi
mz uninstall hello >/dev/null 2>&1

out=$(env -u GH_TOKEN -u MOZHI_GH_TOKEN GITHUB_TOKEN=goodtoken HOME="$SBX/home" node "$LAUNCH" i rg remove mzpkg 2>&1)
rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "registry removed: mzpkg"; then
  ok "cleanup private registry"
else
  bad "cleanup private registry"; echo "    output: $(echo "$out" | head -3 | tr '\n' '|')"
fi

echo ""
echo "rg: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
