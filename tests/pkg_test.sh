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
  sed -i 's/version = "0.1.0"/version = "1.0.0"/' mozhi.toml
  mz pkg zip . >/dev/null 2>&1
  cp mockpkg.mz.pkg.zip "$FIX/assets/"
)

# deppkg v1.0.0 / v1.1.0 / v1.2.0 (registry v2: per-version dist + sha256)
# and apppkg (repo-distributed; its mozhi.toml declares deppkg ^1.0.0)
(
  cd "$FIX"
  for V in 1.0.0 1.1.0 1.2.0; do
    mz pkg new deppkg >/dev/null 2>&1
    cd deppkg
    sed -i "s/version = \"0.1.0\"/version = \"$V\"/" mozhi.toml
    printf 'fn dep_value() { return "dep-%s" }\n' "$V" >> src/mod.mz
    mz pkg zip . >/dev/null 2>&1
    mv deppkg.mz.pkg.zip "../assets/deppkg-$V.mz.pkg.zip"
    SHA=$(node -e "console.log(require('crypto').createHash('sha256').update(require('fs').readFileSync('../assets/deppkg-$V.mz.pkg.zip')).digest('hex'))")
    echo "$SHA deppkg-$V" >> "$FIX/deppkg-shas.txt"
    cd ..
    rm -rf deppkg
  done
  mz pkg new apppkg >/dev/null 2>&1
  cd apppkg
  sed -i 's/version = "0.1.0"/version = "1.0.0"/' mozhi.toml
  python3 - "$PWD/mozhi.toml" <<'PYEOF'
import sys
M = chr(91) + "module" + chr(93)
p = sys.argv[1]
s = open(p).read()
deps = chr(91) + "dependencies" + chr(93) + '\ndepkg_placeholder = "*"'
s = s.replace(M, deps + "\n\n" + M)
s = s.replace('depkg_placeholder = "*"', 'deppkg = "^1.0.0"')
open(p, "w").write(s)
PYEOF
  mz pkg zip . >/dev/null 2>&1
  cp apppkg.mz.pkg.zip "$FIX/assets/"
  cd ..
  # urlpkg: exercises the registry-v2 dist.url download path (no repo)
  mz pkg new urlpkg >/dev/null 2>&1
  cd urlpkg
  sed -i 's/version = "0.1.0"/version = "1.0.0"/' mozhi.toml
  mz pkg zip . >/dev/null 2>&1
  URLSHA=$(node -e "console.log(require('crypto').createHash('sha256').update(require('fs').readFileSync('urlpkg.mz.pkg.zip')).digest('hex'))")
  echo "$URLSHA urlpkg" > "$FIX/urlpkg-sha.txt"
  cp urlpkg.mz.pkg.zip "$FIX/assets/urlpkg-1.0.0.mz.pkg.zip"
)

# registry v2: versions map + checksums; keeps a v1-style entry + legacy lib
SHA10=$(grep ' deppkg-1.0.0' "$FIX/deppkg-shas.txt" | cut -d' ' -f1)
SHA11=$(grep ' deppkg-1.1.0' "$FIX/deppkg-shas.txt" | cut -d' ' -f1)
SHA12=$(grep ' deppkg-1.2.0' "$FIX/deppkg-shas.txt" | cut -d' ' -f1)
URLSHA=$(cut -d' ' -f1 "$FIX/urlpkg-sha.txt")
cat > "$FIX/registry.json" <<EOF
{
  "registry": "mozhi",
  "version": "2.0.0",
  "packages": [
    {"name": "mockpkg", "version": "1.0.0", "repo": "mockcorp/mockpkg",
     "description": "mock repo-distributed package", "category": "test"},
    {"name": "legacylib", "version": "1.0.0", "install": "legacy/legacy.mz",
     "import_as": "legacy", "description": "legacy single-file library"},
    {"name": "deppkg", "description": "versioned dependency fixture", "category": "test",
     "repo": "mockcorp/deppkg",
     "versions": {
       "1.0.0": {"tag": "v1.0.0", "dist": {"asset": "deppkg.mz.pkg.zip", "sha256": "$SHA10"}},
       "1.1.0": {"tag": "v1.1.0", "dist": {"asset": "deppkg.mz.pkg.zip", "sha256": "$SHA11"}},
       "1.2.0": {"tag": "v1.2.0", "dist": {"asset": "deppkg.mz.pkg.zip", "sha256": "$SHA12"}}
     }},
    {"name": "badpkg", "description": "checksum-mismatch fixture", "category": "test",
     "repo": "mockcorp/deppkg",
     "versions": {
       "1.0.0": {"tag": "v1.0.0", "dist": {"asset": "deppkg.mz.pkg.zip", "sha256": "deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef"}}
     }},
    {"name": "urlpkg", "description": "dist.url download fixture", "category": "test",
     "versions": {
       "1.0.0": {"tag": "v1.0.0", "dist": {"url": "http://127.0.0.1:$PORT/assets/urlpkg-1.0.0.mz.pkg.zip", "asset": "urlpkg.mz.pkg.zip", "sha256": "$URLSHA"}}
     }},
    {"name": "apppkg", "version": "1.0.0", "repo": "mockcorp/apppkg",
     "description": "package with a dependency", "category": "test"}
  ]
}
EOF

cat > "$FIX/releases/mockcorp__mockpkg__latest.json" <<EOF
{"tag_name": "v1.0.0",
 "assets": [{"name": "mockpkg.mz.pkg.zip",
             "browser_download_url": "http://127.0.0.1:$PORT/assets/mockpkg.mz.pkg.zip"}]}
EOF
cp "$FIX/releases/mockcorp__mockpkg__latest.json" "$FIX/releases/mockcorp__mockpkg__tag_v1.0.0.json"

for V in 1.0.0 1.1.0 1.2.0; do
cat > "$FIX/releases/mockcorp__deppkg__tag_v$V.json" <<EOF
{"tag_name": "v$V",
 "assets": [{"name": "deppkg.mz.pkg.zip",
             "browser_download_url": "http://127.0.0.1:$PORT/assets/deppkg-$V.mz.pkg.zip"}]}
EOF
done
cat > "$FIX/releases/mockcorp__deppkg__latest.json" <<EOF
{"tag_name": "v1.2.0",
 "assets": [{"name": "deppkg.mz.pkg.zip",
             "browser_download_url": "http://127.0.0.1:$PORT/assets/deppkg-1.2.0.mz.pkg.zip"}]}
EOF
cat > "$FIX/releases/mockcorp__apppkg__latest.json" <<EOF
{"tag_name": "v1.0.0",
 "assets": [{"name": "apppkg.mz.pkg.zip",
             "browser_download_url": "http://127.0.0.1:$PORT/assets/apppkg.mz.pkg.zip"}]}
EOF
cp "$FIX/releases/mockcorp__apppkg__latest.json" "$FIX/releases/mockcorp__apppkg__tag_v1.0.0.json"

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
export MOZHI_NXMIRROR_URL="http://127.0.0.1:$PORT"
export MOZHI_LIBS_URL="http://127.0.0.1:$PORT/libs/"
export MOZHI_NO_AI=1

WORK="$SBX/work"
mkdir -p "$WORK"

# ---------------------------------------------------------------- launcher basics
for f in npm/lib/zip.js npm/lib/registry.js npm/lib/gh.js npm/lib/pkgman.js npm/lib/scaffold.js npm/lib/cli.js npm/lib/semver.js npm/lib/publish.js npm/bin/mozhi.js; do
  check "launcher syntax: $f" 0 node --check "$ROOT/$f"
done

check "help includes package manager section" 0 bash -c "mz --help | grep -q 'package manager'"
check "passthrough: mozhi --version" 0 bash -c "$BIN --version | grep -Eq '^Mozhi [0-9]+\.[0-9]+\.[0-9]+(-[A-Za-z0-9.]+)?$'"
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

# ---------------------------------------------------------------- semver unit checks
check "semver: parse/satisfies/bestMatch" 0 node -e "
const sv = require('$ROOT/npm/lib/semver.js');
const t = (c) => { if (!c) process.exit(1); };
t(sv.satisfies('1.2.3', '1.2.3'));
t(!sv.satisfies('1.2.4', '1.2.3'));
t(sv.satisfies('1.9.0', '^1.2.3'));
t(!sv.satisfies('2.0.0', '^1.2.3'));
t(sv.satisfies('1.2.9', '~1.2.3'));
t(!sv.satisfies('1.3.0', '~1.2.3'));
t(sv.satisfies('1.5.0', '>=1.0.0 <2.0.0'));
t(!sv.satisfies('2.0.0', '>=1.0.0 <2.0.0'));
t(sv.satisfies('0.0.1', '*'));
t(sv.bestMatch(['1.0.0','1.1.0','1.2.0'], '^1.0.0') === '1.2.0');
t(sv.bestMatch(['1.0.0','1.1.0'], '>=1.2.0') === null);
t(sv.bestMatch(['1.0.0','1.1.0'], '<1.1.0') === '1.0.0');
let threw = false;
try { sv.parseRange('banana'); } catch { threw = true; }
t(threw);
"

check "manifest: dependencies section parsed" 0 node -e "
const pkgman = require('$ROOT/npm/lib/pkgman.js');
const M = String.fromCharCode(91);
const text = M+'package]\nname = \"app\"\n'+M+'dependencies]\nstrings = \">=1.0.0 <2.0.0\"\ndatetime = \"^1.0.0\"\n'+M+'module]\nentry = \"src/mod.mz\"\n';
const m = pkgman.parseManifest(text);
if (m.name !== 'app') process.exit(1);
if (m.dependencies.strings !== '>=1.0.0 <2.0.0') process.exit(1);
if (m.dependencies.datetime !== '^1.0.0') process.exit(1);
if (m.entry !== 'src/mod.mz') process.exit(1);
"

# ---------------------------------------------------------------- scaffold lifecycle
cd "$WORK"
check "pkg new: scaffold" 0 mz pkg new mypkg
check "scaffold emits mozhi.toml" 0 bash -c "test -f '$WORK/mypkg/mozhi.toml' && ! test -f '$WORK/mypkg/package.toml'"
check "scaffold manifest has [module] section" 0 node -e "
const fs = require('fs');
const s = fs.readFileSync('$WORK/mypkg/mozhi.toml', 'utf8');
const M = String.fromCharCode(91) + 'module' + String.fromCharCode(93);
process.exit(s.includes(M) ? 0 : 1);
"
check "pkg init: alias scaffolds too" 0 bash -c "cd '$WORK' && mz pkg init initpkg"
check "pkg check: scaffold valid" 0 bash -c "cd '$WORK/mypkg' && mz pkg check"
check "mozhi test: scaffold test passes" 0 bash -c "cd '$WORK/mypkg' && $BIN test"
check "pkg test: launcher runs package tests" 0 bash -c "cd '$WORK/mypkg' && MOZHI_BIN=$BIN mz pkg test"
check "pkg zip: builds <name>.mz.pkg.zip" 0 bash -c "cd '$WORK/mypkg' && mz pkg zip && test -f mypkg.mz.pkg.zip"
check "pkg build: alias works" 0 bash -c "cd '$WORK/mypkg' && mz pkg build && test -f mypkg.mz.pkg.zip"
assert_out "pkg info: shows manifest fields" "mypkg" bash -c "cd '$WORK/mypkg' && mz pkg info"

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

# ---------------------------------------------------------------- registry v2 + deps
check "install v2 registry package resolves checksum" 0 bash -c "cd '$WORK' && mz install deppkg"
assert_out "installed deppkg resolves to newest" "dep-1.2.0" bash -c "cd '$WORK' && printf 'import deppkg\necho(deppkg.dep_value())\n' > dv.mz && $BIN run dv.mz"
check "uninstall deppkg" 0 mz uninstall deppkg

check "install exact version via constraint from deps path" 0 bash -c "cd '$WORK' && mz install deppkg@v1.0.0"
assert_out "deppkg 1.0.0 content" "dep-1.0.0" bash -c "cd '$WORK' && printf 'import deppkg\necho(deppkg.dep_value())\n' > dv.mz && $BIN run dv.mz"

check "pkg update moves to newest release" 0 bash -c "cd '$WORK' && mz pkg update deppkg"
assert_out "updated deppkg is 1.2.0" "dep-1.2.0" bash -c "cd '$WORK' && printf 'import deppkg\necho(deppkg.dep_value())\n' > dv.mz && $BIN run dv.mz"
check "uninstall deppkg after update" 0 mz uninstall deppkg

check "checksum mismatch is rejected" 1 bash -c "cd '$WORK' && mz install badpkg"
check "badpkg was not installed" 1 bash -c "test -d '$HOME/.mozhi/pkg/badpkg'"

check "install package with dependency (recursive)" 0 bash -c "cd '$WORK' && mz install apppkg"
assert_out "dependency deppkg auto-installed" "deppkg" mz list
assert_out "apppkg imports" "hello, app!" bash -c "cd '$WORK' && printf 'import apppkg\necho(apppkg.hello(\"app\"))\n' > av.mz && $BIN run av.mz"
assert_out "dependency resolves ^1.0.0 to 1.2.0" "dep-1.2.0" bash -c "cd '$WORK' && printf 'import deppkg\necho(deppkg.dep_value())\n' > dv2.mz && $BIN run dv2.mz"
check "uninstall apppkg" 0 mz uninstall apppkg

check "--no-deps skips dependency install" 0 bash -c "cd '$WORK' && mz install --no-deps apppkg && mz uninstall apppkg && mz uninstall deppkg"

assert_out "pkg info: installed package origin" "mockcorp/apppkg" bash -c "cd '$WORK' && mz install apppkg >/dev/null && mz pkg info apppkg; mz uninstall apppkg; mz uninstall deppkg"

# dist.url download path (registry v2 without a repo)
check "install via dist.url + checksum" 0 bash -c "cd '$WORK' && mz install urlpkg && mz uninstall urlpkg"

# ---------------------------------------------------------------- publish flow (mock API)
PP="$WORK/pubpkg"
(
  cd "$WORK"
  mz pkg new pubpkg >/dev/null 2>&1
  cd pubpkg
  sed -i 's/version = "0.1.0"/version = "1.0.0"/' mozhi.toml
  git init -q .
  git -c user.email=t@t -c user.name=t add -A
  git -c user.email=t@t -c user.name=t commit -qm "initial"
  git remote add origin https://github.com/mockcorp/pubpkg.git
)
check "publish: dry run creates nothing" 0 bash -c "cd '$PP' && GITHUB_TOKEN=t mz pkg publish --dry-run"
check "publish: dry run produced no release" 0 bash -c "test ! -f '$FIX/published/mockcorp__pubpkg/release.json'"
check "publish: without token fails cleanly" 1 bash -c "cd '$PP' && env -u GITHUB_TOKEN mz pkg publish"
check "publish: dirty tree rejected" 1 bash -c "cd '$PP' && echo x >> README.md; GITHUB_TOKEN=t mz pkg publish; rc=\$?; git -c user.email=t@t -c user.name=t checkout -- README.md; exit \$rc"
check "publish: creates release + assets" 0 bash -c "cd '$PP' && GITHUB_TOKEN=t mz pkg publish > '$WORK/publish-out.txt'"
check "publish: release recorded by mock" 0 bash -c "test -f '$FIX/published/mockcorp__pubpkg/release.json'"
check "publish: zip + checksums uploaded" 0 node -e "
const st = JSON.parse(require('fs').readFileSync('$FIX/published/mockcorp__pubpkg/release.json', 'utf8'));
const names = st.release.assets.map(a => a.name).sort();
if (JSON.stringify(names) !== JSON.stringify(['checksums-sha256.txt', 'pubpkg.mz.pkg.zip'])) process.exit(1);
if (st.release.tag_name !== 'v1.0.0') process.exit(1);
"
assert_out "publish: output includes registry entry guidance" "mozhi-registry.json" cat "$WORK/publish-out.txt"
assert_out "publish: output includes sha256" "sha256" cat "$WORK/publish-out.txt"
assert_out "publish: registry entry carries versions map" '"versions"' grep -o '"versions"' "$WORK/publish-out.txt"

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
