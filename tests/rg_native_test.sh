#!/usr/bin/env bash
# Native registry manager (`mz i rg`) end-to-end tests — the interpreter
# binary's port of the npm launcher registry manager (3.16.4).
#
# Covers the same five required categories as tests/rg_test.sh, plus the
# ZIP release-install path unique to the native binary:
#   1. success            add / list / search / install / uninstall / remove
#   2. failure            usage errors, unknown names, duplicates, unsafe removal
#   3. corrupted metadata invalid JSON, missing packages array, bad entries, duplicates
#   4. network errors     unreachable hosts, failed updates, offline cache fallback
#   5. private repos      token-gated mock GitHub; token never persisted or printed
#   + release installs    deflate + stored zips, checksum verification, traversal
#                         rejection, local .zip package archives
#
# Fully offline: GitHub raw/API/release traffic goes to tests/rg_mock_server.py
# (extended in 3.16.4 with release + asset endpoints); everything else uses
# local fixture directories. Installs run in a scratch directory so the
# repository itself is never touched.
#
# Run:  bash tests/rg_native_test.sh
#       MZ_BIN=/path/to/mozhi bash tests/rg_native_test.sh

set -u
cd "$(dirname "$0")/.."
ROOT=$(pwd)
MZ_BIN="${MZ_BIN:-$ROOT/interpreter/build/mozhi}"

if [ ! -x "$MZ_BIN" ]; then
    echo "rg-native: interpreter binary not found at $MZ_BIN"
    echo "  build it first: make -C interpreter MOZHI_NATIVE=0"
    exit 1
fi

PASS=0
FAIL=0
SBX=$(mktemp -d /tmp/mozhi-rg-native.XXXXXX)
WORK="$SBX/work"           # install cwd (local .pkg scope)
PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
mkdir -p "$WORK"

cleanup() {
    [ -n "${SRV_PID:-}" ] && kill "$SRV_PID" 2>/dev/null
    rm -rf "$SBX"
}
trap cleanup EXIT

ok()  { PASS=$((PASS+1)); echo "  rg-native: $1"; }
bad() { FAIL=$((FAIL+1)); echo "  rg-native: FAIL — $1"; }

# mz [TOKEN=1] [OUT=file] cmd... — token env vars are stripped so tests are
# deterministic regardless of the caller's environment.
mz() {
    local out_file=""
    if [ -n "${OUT:-}" ]; then out_file="$OUT"; fi
    local with_token="${TOKEN:-}"
    local -a envargs=(env -u GITHUB_TOKEN -u GH_TOKEN -u MOZHI_GH_TOKEN -u MOZHI_GITHUB_TOKEN
                      HOME="$SBX/home" MOZHI_HOME="$SBX/home/.mozhi")
    if [ -n "$with_token" ]; then envargs+=("GITHUB_TOKEN=goodtoken"); fi
    if [ -n "$out_file" ]; then
        (cd "$WORK" && "${envargs[@]}" "$MZ_BIN" "$@") >"$out_file" 2>&1
        OUT=""
    else
        (cd "$WORK" && "${envargs[@]}" "$MZ_BIN" "$@")
    fi
}

# expect <desc> <expected_rc> <expected-substring> <cmd...>
expect() {
    local desc="$1" want_rc="$2" want_sub="$3"
    shift 3
    local got
    got=$(mz "$@" 2>&1)
    local rc=$?
    if [ "$rc" = "$want_rc" ] && printf '%s' "$got" | grep -q "$want_sub"; then
        ok "$desc"
    else
        bad "$desc — want rc=$want_rc + /$want_sub/, got rc=$rc:"
        printf '%s\n' "$got" | sed 's/^/      /'
    fi
}

CFG="$SBX/home/.mozhi/registries.json"
LIBS="$SBX/home/.mozhi/libs"

# --- script fixtures for run tests ----------------------------------------
cat > "$WORK/import-random.mz" <<'EOF'
import Random
print(version())
EOF
cat > "$WORK/import-zippkg.mz" <<'EOF'
import ZipPkg as Z
print(Z.version())
EOF

# --- fixture: local directory registry (npm parity) ----------------------
FIX="$SBX/fixture-registry"
mkdir -p "$FIX/pkgs"
cat > "$FIX/mozhi-registry.json" <<'JSON'
{
  "registry": "fixture",
  "version": "1.0.0",
  "packages": [
    { "name": "Random", "version": "1.0.0",
      "description": "local fixture random helpers",
      "source": "pkgs/random.mz" },
    { "name": "hello", "version": "1.0.0",
      "description": "local fixture hello",
      "source": "pkgs/hello.mz", "import_as": "hello" }
  ]
}
JSON
printf 'fn version() {\n    return "1.0.0"\n}\n' > "$FIX/pkgs/random.mz"
printf 'fn version() {\n    return "1.0.0"\n}\n' > "$FIX/pkgs/hello.mz"

# --- fixture: corrupt local registries ------------------------------------
mkdir -p "$SBX/fixture-corrupt" "$SBX/fixture-schema" "$SBX/fixture-dup"
printf '{"registry": "bad", "packages": [ {"name": "x", ' > "$SBX/fixture-corrupt/mozhi-registry.json"
printf '{"registry": "bad", "stuff": []}' > "$SBX/fixture-schema/mozhi-registry.json"
cat > "$SBX/fixture-dup/mozhi-registry.json" <<'JSON'
{ "registry": "bad", "packages": [
  { "name": "dup", "version": "1.0.0", "source": "pkgs/a.mz" },
  { "name": "dup", "version": "2.0.0", "source": "pkgs/b.mz" } ] }
JSON

# --- fixture: local default registry (file://) -----------------------------
DEFAULT_FIX="$SBX/default-registry"
mkdir -p "$DEFAULT_FIX/pkgs"
cat > "$DEFAULT_FIX/mozhi-registry.json" <<'JSON'
{ "registry": "default-fixture", "version": "1.0.0",
  "packages": [ { "name": "defonly", "version": "1.0.0",
                  "description": "only in the default registry",
                  "source": "pkgs/defonly.mz" } ] }
JSON
printf 'fn version() {\n    return "1.0.0"\n}\n' > "$DEFAULT_FIX/pkgs/defonly.mz"

# --- mock GitHub (manifests + releases) -----------------------------------
python3 "$ROOT/tests/rg_mock_server.py" "$PORT" &
SRV_PID=$!
sleep 0.4
export MOZHI_GH_RAW="http://127.0.0.1:$PORT/raw"
export MOZHI_GH_API="http://127.0.0.1:$PORT/api"
export MOZHI_REGISTRY_URL="file://$DEFAULT_FIX/mozhi-registry.json"

echo "== category 1: success =="
expect "bare mz i rg shows help + registries" 0 "configured registries" i rg
expect "mz i rg add <local-dir>" 0 "registry added: fixture-registry" i rg add "$FIX"
mode=$(stat -c %a "$CFG" 2>/dev/null)
if [ "$mode" = "600" ]; then ok "config file mode is 0600 (got $mode)"; else bad "config mode is $mode, want 600"; fi
expect "mz i rg list shows it" 0 "fixture-registry" i rg list
expect "mz rg list alias works" 0 "fixture-registry" rg list
# the alias form on a second source directory (same-source dup would be RG1002)
cp -r "$FIX" "$SBX/fixture-alias"
expect "mz add rg alias form works" 0 "registry added: mzpkg2" add rg "$SBX/fixture-alias" --name mzpkg2
expect "cross-registry search finds Random" 0 "Random" i rg search Random
expect "default registry resolves defonly" 0 "installed: defonly" install defonly
mz uninstall defonly >/dev/null 2>&1
expect "install Random from registry-relative source" 0 "installed: Random" install Random
if [ -s "$LIBS/Random.mz" ]; then ok "Random.mz landed in ~/.mozhi/libs"; else bad "Random.mz missing from ~/.mozhi/libs"; fi
expect "import Random resolves from ~/.mozhi/libs" 0 "1.0.0" run "$WORK/import-random.mz"
expect "uninstall Random (ledger)" 0 "uninstalled Random" uninstall Random
expect "install hello (import_as name)" 0 "installed: hello" install hello
if [ -f "$LIBS/.mozhi-libs.json" ] && grep -q '"registry": "fixture-registry"' "$LIBS/.mozhi-libs.json"; then
    ok "libs ledger records the source registry"
else
    bad "libs ledger missing or missing registry attribution"
fi
expect "uninstall hello (ledger)" 0 "uninstalled hello" uninstall hello
expect "rg remove (no installed pkgs left)" 0 "registry removed" i rg remove mzpkg2

echo "== category 1b: release-tag installs (ZIP + checksums) =="
expect "add the release registry (URL kind)" 0 "registry added: relmzpkg" i rg add "http://127.0.0.1:$PORT/url/rel" --name relmzpkg
expect "install ZipPkg from the release (deflate zip)" 0 "installed ZipPkg" install ZipPkg
if [ -f "$WORK/.pkg/ZipPkg/mozhi.toml" ]; then ok "ZipPkg tree extracted"; else bad "ZipPkg tree missing"; fi
expect "run the installed ZipPkg" 0 "1.0.0" run "$WORK/import-zippkg.mz"
expect "uninstall ZipPkg" 0 "uninstalled ZipPkg" uninstall ZipPkg
expect "install ZipStored (stored / method 0 zip)" 0 "installed ZipStored" install ZipStored
mz uninstall ZipStored >/dev/null 2>&1
expect "checksum-mismatch release -> PKG001" 1 "does not match the published checksum" install BadPkg
expect "asset-less release -> PKG001" 1 "has no" install NoPkg
expect "rg update refreshes caches (default ok)" 0 "updated: relmzpkg" i rg update

echo "== category 2: failure =="
expect "rg add without spec -> RG1001" 1 "RG1001" i rg add
expect "rg add bad spec -> RG1001" 1 "RG1001" i rg add "not a spec!"
expect "rg remove unknown -> RG1003" 1 "RG1003" i rg remove nope
expect "rg update unknown -> RG1003" 1 "RG1003" i rg update nope
expect "rg search without query -> RG1001" 1 "RG1001" i rg search
expect "rg unknown subcommand -> RG1001" 1 "RG1001" i rg frobnicate
expect "rg add duplicate name -> RG1002" 1 "RG1002" i rg add "$FIX" --name fixture-registry
expect "mz explain RG3001 works" 0 "registry is private" explain RG3001

# RG4001: install a package from the fixture registry, then try to remove it
mz install Random >/dev/null 2>&1
expect "remove registry with installed pkg -> RG4001" 1 "RG4001" i rg remove fixture-registry
expect "--force overrides the safety check" 0 "registry removed" i rg remove fixture-registry --force
mz uninstall Random >/dev/null 2>&1

echo "== category 3: corrupted metadata =="
expect "invalid JSON manifest -> RG2002" 1 "RG2002" i rg add "$SBX/fixture-corrupt"
expect "manifest without packages array -> RG2003" 1 "RG2003" i rg add "$SBX/fixture-schema"
expect "duplicate package names -> RG2003" 1 "RG2003" i rg add "$SBX/fixture-dup"
expect "URL registry with corrupt manifest -> RG2002" 1 "RG2002" i rg add "http://127.0.0.1:$PORT/url/corrupt"
expect "unknown package name -> PKG001 with registry hint" 1 "mz i rg add" install totally-unknown-pkg

echo "== category 4: network errors =="
expect "connection refused -> RG2001" 1 "RG2001" i rg add "http://127.0.0.1:1/" --name deadreg
expect "URL registry with dead manifest -> RG2004" 1 "RG2004" i rg add "http://127.0.0.1:$PORT/url/dead"

# offline cache fallback: add via the mock, break the URL in config,
# search must still find packages through the cached copy
mz i rg add "http://127.0.0.1:$PORT/url" --name urldemo >/dev/null 2>&1
sed -i "s|http://127.0.0.1:$PORT/url|http://127.0.0.1:1/urldemo|" "$CFG"
out=$(mz i rg search urlpkg 2>&1)
if printf '%s' "$out" | grep -qF "urlpkg" && printf '%s' "$out" | grep -qF "(cache)"; then
    ok "offline search falls back to cached metadata"
else
    bad "offline cache fallback"; printf '%s\n' "$out" | head -4 | sed 's/^/      /'
fi
out=$(mz i rg update 2>&1); rc=$?
if [ "$rc" = "1" ] && printf '%s' "$out" | grep -qF "failed:  urldemo"; then
    ok "update reports failed registry and exits 1"
else
    bad "update failure reporting (rc=$rc)"; printf '%s\n' "$out" | head -4 | sed 's/^/      /'
fi

echo "== category 5: private repos =="
expect "private add without token -> RG3001 + remediation" 1 "GITHUB_TOKEN" i rg add priv/mzpkg

# token leakage checks on the failure path
OUT="$SBX/priv-add.log" mz i rg add priv/mzpkg >/dev/null 2>&1
if grep -q "goodtoken" "$SBX/priv-add.log"; then
    bad "token leaked into rg add output"
else
    ok "token never printed in rg add output"
fi
if [ -f "$CFG" ] && grep -q "goodtoken" "$CFG"; then
    bad "token persisted into registries.json"
else
    ok "token never persisted in registries.json"
fi

# with token -> success; still never persisted or printed
OUT="$SBX/priv-add2.log" TOKEN=1 mz i rg add priv/mzpkg
if [ $? = 0 ]; then ok "private registry added with token"; else bad "private add with token failed"; fi
if grep -q "goodtoken" "$SBX/priv-add2.log"; then
    bad "token printed (env path)"
else
    ok "token never printed (env path)"
fi
if grep -q "goodtoken" "$CFG"; then
    bad "token persisted (env path)"
else
    ok "token never persisted (env path)"
fi
TOKEN=1 expect "install hello from the private registry" 0 "installed: hello" install hello
OUT="$SBX/priv-install.log" mz uninstall hello >/dev/null 2>&1
if grep -q "goodtoken" "$SBX/priv-install.log"; then
    bad "token leaked during uninstall"
else
    ok "token never printed during uninstall"
fi

echo "== category 6: ZIP safety =="
python3 - "$SBX" <<'PY'
import io, sys, zipfile, os
sbx = sys.argv[1]
buf = io.BytesIO()
with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("LocalPkg/mozhi.toml",
               '[package]\nname = "LocalPkg"\nversion = "1.0.0"\nentry = "src/mod.mz"\n')
    z.writestr("LocalPkg/src/mod.mz", 'fn version() {\n    return "1.0.0"\n}\n')
open(os.path.join(sbx, "localpkg.mz.pkg.zip"), "wb").write(buf.getvalue())
bad_zip = io.BytesIO()
with zipfile.ZipFile(bad_zip, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("../evil.txt", "pwned\n")
open(os.path.join(sbx, "evil.zip"), "wb").write(bad_zip.getvalue())
open(os.path.join(sbx, "notazip.zip"), "wb").write(b"this is not a zip file at all 1234567890")
PY
mz install "$SBX/localpkg.mz.pkg.zip" >/dev/null 2>&1
if [ -f "$WORK/.pkg/LocalPkg/mozhi.toml" ]; then
    ok "local .zip package archive installs"
else
    bad "local .zip install failed"
fi
if [ ! -e "$WORK/evil.txt" ] && [ ! -e "$SBX/evil.txt" ] && [ ! -e "$WORK/.pkg/evil.txt" ]; then
    ok "traversal zip entry rejected"
else
    bad "traversal zip ESCAPED"
fi
expect "traversal zip install -> PKG002 diagnostic" 1 "PKG002" install "$SBX/evil.zip"
expect "non-zip archive rejected -> PKG002" 1 "PKG002" install "$SBX/notazip.zip"

echo ""
echo "rg-native: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
