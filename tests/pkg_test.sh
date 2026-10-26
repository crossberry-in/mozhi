#!/usr/bin/env bash
# Mozhi package manager (npm launcher) end-to-end tests.
#
# Fully offline: registry and GitHub API traffic goes to a local mock
# server (tests/pkg_mock_server.py); installs land in a sandboxed HOME.
# Requires: node >= 22, python3, and a built interpreter for the
# import-resolution checks.
#
# Run from anywhere:  bash tests/pkg_test.sh

set -u
cd "$(dirname "$0")/.."
ROOT=$(pwd)
BIN="$ROOT/interpreter/build/mozhi"
LAUNCH="$ROOT/npm/bin/mozhi.js"

if [ ! -x "$BIN" ]; then
  echo "pkg: interpreter not built — run make -C interpreter first" >&2
  exit 1
fi

PASS=0
FAIL=0
SBX=$(mktemp -d /tmp/mozhi-pkg-test.XXXXXX)
PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')

cleanup() {
  [ -n "${SRV_PID:-}" ] && kill "$SRV_PID" 2>/dev/null
  rm -rf "$SBX"
}
trap cleanup EXIT

ok()   { PASS=$((PASS+1)); echo "  pkg: $1"; }
bad()  { FAIL=$((FAIL+1)); echo "  pkg: FAIL — $1"; }

# check <desc> <expected_rc> <cmd...>
check() {
  local desc="$1" want="$2"; shift 2
  local rc
  "$@" >/dev/null 2>&1
  rc=$?
  if [ "$rc" = "$want" ]; then ok "$desc"; else bad "$desc (rc=$rc want=$want)"; fi
}

# assert_out <desc> <pattern> <cmd...>   (pattern is ERE, output+stderr)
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

# `mz` shim on PATH so bash -c subshells see it exactly like real users do
mkdir -p "$SBX/bin"
cat > "$SBX/bin/mz" <<EOF
#!/usr/bin/env bash
exec node "$LAUNCH" "\$@"
EOF
chmod +x "$SBX/bin/mz"
export PATH="$SBX/bin:$PATH"

# ---------------------------------------------------------------- fixtures
FIX="$SBX/fixture"
mkdir -p "$FIX/releases" "$FIX/assets" "$FIX/libs/legacy"

# a real package zip built with the scaffolder
export HOME="$SBX/home-fixture"
mkdir -p "$HOME"
(
  cd "$FIX"
  mz pkg new mockpkg >/dev/null 2>&1
  cd mockpkg
  sed -i 's/version = "0.1.0"/version = "1.0.0"/' package.toml
  mz pkg zip . >/dev/null 2>&1
  cp mockpkg.mz.pkg.zip "$FIX/assets/"
)

cat > "$FIX/registry.json" <<EOF
{
  "registry": "mozhi",
  "version": "1.0.0",
  "packages": [
    {"name": "mockpkg", "version": "1.0.0", "repo": "mockcorp/mockpkg",
     "description": "mock repo-distributed package", "category": "test"},
    {"name": "legacylib", "version": "1.0.0", "install": "legacy/legacy.mz",
     "import_as": "legacy", "description": "legacy single-file library"}
  ]
}
EOF

cat > "$FIX/releases/mockcorp__mockpkg__latest.json" <<EOF
{"tag_name": "v1.0.0",
 "assets": [{"name": "mockpkg.mz.pkg.zip",
             "browser_download_url": "http://127.0.0.1:$PORT/assets/mockpkg.mz.pkg.zip"}]}
EOF
cp "$FIX/releases/mockcorp__mockpkg__latest.json" "$FIX/releases/mockcorp__mockpkg__tag_v1.0.0.json"

cat > "$FIX/libs/legacy/legacy.mz" <<'EOF'
fn legacy_hello() { return "legacy-ok" }
EOF

# malicious zip with a traversal entry
python3 - <<PYEOF
import zipfile
with zipfile.ZipFile("$FIX/../slip.mz.pkg.zip", "w") as z:
    z.writestr("../evil.mz", "fn x() {}")
    z.writestr("ok.mz", "fn y() {}")
PYEOF

python3 tests/pkg_mock_server.py "$PORT" "$FIX" > /dev/null 2>&1 &
SRV_PID=$!
for _ in $(seq 1 50); do
  if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then exec 3>&-; break; fi
  sleep 0.1
done

export HOME="$SBX/home"
mkdir -p "$HOME"
export MOZHI_REGISTRY_URL="http://127.0.0.1:$PORT/mozhi-registry.json"
export MOZHI_GH_API="http://127.0.0.1:$PORT/gh"
export MOZHI_LIBS_URL="http://127.0.0.1:$PORT/libs/"
export MOZHI_NO_AI=1

WORK="$SBX/work"
mkdir -p "$WORK"

# ---------------------------------------------------------------- launcher basics
for f in npm/lib/zip.js npm/lib/registry.js npm/lib/gh.js npm/lib/pkgman.js npm/lib/scaffold.js npm/lib/cli.js npm/bin/mozhi.js; do
  check "launcher syntax: $f" 0 node --check "$ROOT/$f"
done

check "help includes package manager section" 0 bash -c "mz --help | grep -q 'package manager'"
check "passthrough: mozhi --version" 0 bash -c "$BIN --version | grep -Eq '^Mozhi [0-9]+\.[0-9]+\.[0-9]+$'"
assert_out "passthrough: script run works" "hello" bash -c "cd '$WORK' && printf 'echo(\"hello\")\n' > p.mz && $BIN run p.mz"

# ---------------------------------------------------------------- zip unit checks
check "zip round-trip writer→reader" 0 node -e "
const {writeZip, readZip} = require('$ROOT/npm/lib/zip.js');
const files = new Map([['pkg/package.toml', Buffer.from('[package]\nname = \"pkg\"\nversion = \"1.0.0\"\n')], ['pkg/src/mod.mz', Buffer.from('fn a() { return 1 }')]]);
const buf = writeZip(files);
const back = readZip(buf);
if (back.get('pkg/src/mod.mz').toString() !== 'fn a() { return 1 }') process.exit(1);
if (back.get('pkg/package.toml').toString().indexOf('pkg') < 0) process.exit(1);
"

check "zip reader: traversal entry rejected" 0 node -e "
const {readZip} = require('$ROOT/npm/lib/zip.js');
const buf = require('fs').readFileSync('$FIX/../slip.mz.pkg.zip');
try { readZip(buf); process.exit(1); } catch (e) { process.exit(/unsafe/.test(e.message) ? 0 : 1); }
"

check "zip reader: missing package.toml rejected" 0 node -e "
const {writeZip, readZip} = require('$ROOT/npm/lib/zip.js');
const pkgman = require('$ROOT/npm/lib/pkgman.js');
const buf = writeZip(new Map([['only-file.mz', Buffer.from('fn a() {}')]]));
try { pkgman.verifyZip(readZip(buf)); process.exit(1); }
catch (e) { process.exit(/package.toml/.test(e.message) ? 0 : 1); }
"

check "verify: manifest without name rejected" 0 node -e "
const {writeZip, readZip} = require('$ROOT/npm/lib/zip.js');
const pkgman = require('$ROOT/npm/lib/pkgman.js');
const buf = writeZip(new Map([['package.toml', Buffer.from('[package]\nversion = \"1.0.0\"\n')], ['src/mod.mz', Buffer.from('fn a() {}')]]));
try { pkgman.verifyZip(readZip(buf)); process.exit(1); }
catch (e) { process.exit(/name/.test(e.message) ? 0 : 1); }
"

check "verify: name mismatch rejected" 0 node -e "
const {writeZip, readZip} = require('$ROOT/npm/lib/zip.js');
const pkgman = require('$ROOT/npm/lib/pkgman.js');
const buf = writeZip(new Map([['package.toml', Buffer.from('[package]\nname = \"aaa\"\nversion = \"1.0.0\"\n')], ['src/mod.mz', Buffer.from('fn a() {}')]]));
try { pkgman.verifyZip(readZip(buf), 'bbb'); process.exit(1); }
catch (e) { process.exit(/match/.test(e.message) ? 0 : 1); }
"

# ---------------------------------------------------------------- scaffold lifecycle
cd "$WORK"
check "pkg new: scaffold" 0 mz pkg new mypkg
check "pkg check: scaffold valid" 0 bash -c "cd '$WORK/mypkg' && mz pkg check"
check "mozhi test: scaffold test passes" 0 bash -c "cd '$WORK/mypkg' && $BIN test"
check "pkg zip: builds <name>.mz.pkg.zip" 0 bash -c "cd '$WORK/mypkg' && mz pkg zip && test -f mypkg.mz.pkg.zip"

# ---------------------------------------------------------------- local install
check "install local zip" 0 bash -c "cd '$WORK' && mz install ./mypkg/mypkg.mz.pkg.zip"
assert_out "list shows installed package" "mypkg" mz list
cat > "$WORK/use.mz" <<'EOF'
import mypkg
echo(mypkg.hello("install"))
EOF
assert_out "interpreter imports installed package" "hello, install!" bash -c "cd '$WORK' && $BIN run use.mz"
check "install local directory" 0 bash -c "cd '$WORK' && mz install ./mypkg"
check "uninstall" 0 mz uninstall mypkg
assert_out "post-uninstall import says not installed" "package 'mypkg' is not installed" bash -c "cd '$WORK' && $BIN --no-color run use.mz"
assert_out "post-uninstall help names mz install" "mz install mypkg" bash -c "cd '$WORK' && $BIN --no-color run use.mz"

# ---------------------------------------------------------------- registry + git flows
check "install from registry (repo release flow)" 0 bash -c "cd '$WORK' && mz install mockpkg"
assert_out "origin records repo + tag" "mockcorp/mockpkg" bash -c "grep -o 'mockcorp/mockpkg' '$HOME/.mozhi/pkg/mockpkg/.mozhi-pkg.json'"
assert_out "interpreter imports registry package" "hello, mock!" bash -c "cd '$WORK' && printf 'import mockpkg\necho(mockpkg.hello(\"mock\"))\n' > r.mz && $BIN run r.mz"
check "uninstall registry package" 0 mz uninstall mockpkg

check "install name@tag" 0 bash -c "cd '$WORK' && mz install mockpkg@v1.0.0 && mz uninstall mockpkg"
check "install @owner/repo directly" 0 bash -c "cd '$WORK' && mz install @mockcorp/mockpkg && mz uninstall mockpkg"

assert_out "unknown registry name is helpful" "mz install @username/repo" bash -c "cd '$WORK' && mz install nosuchthing123"

# legacy single-file lib (registry libs resolve through the import_as alias)
check "install legacy single-file lib" 0 bash -c "cd '$WORK' && mz add legacylib"
assert_out "interpreter imports legacy lib via registry alias" "legacy-ok" bash -c "cd '$WORK' && printf 'import legacy from \"legacylib\"\necho(legacy.legacy_hello())\n' > l.mz && $BIN run l.mz"
check "uninstall legacy lib" 0 mz uninstall legacylib

# search
assert_out "search finds registry package" "mockpkg" bash -c "cd '$WORK' && mz search mock"

# arg validation
check "install with no args fails" 1 mz install
check "invalid @spec fails" 1 bash -c "cd '$WORK' && mz install @notaspec"

# ---------------------------------------------------------------- diagnostics JSON
assert_out "JSON diagnostics carry install hint" "mz install demo" bash -c "cd '$WORK' && printf 'import demo\n' > d.mz && $BIN --json run d.mz"

echo ""
echo "pkg: $PASS passed, $FAIL failed"
[ "$FAIL" = "0" ]
