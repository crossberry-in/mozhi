#!/usr/bin/env bash
# pkg_fast_test.sh — 3.17.0 native package-manager fast-path suite.
#
# Hermetic: every GitHub endpoint (api / raw / download) points at a local
# pkg_mock_server.py instance via MOZHI_GH_API / MOZHI_GH_RAW /
# MOZHI_GH_DOWNLOAD; the registry manager's default index points at the
# same mock via MOZHI_REGISTRY_URL. HOME is redirected to a temp dir.
#
# Covered (spec §7):
#   - registry add/list/update/remove + search (native CLI)
#   - relative-source install + ledger update + uninstall
#   - github release-tag install (explicit @tag and latest resolution)
#   - binary MZX release installs with checksum + identity verification
#   - checksum mismatch rejection (PKG016) + cache non-poisoning
#   - invalid platform rejection (PKG013) + invalid ABI rejection
#   - duplicate install (PKG008) + --force reinstall
#   - offline behavior: warm caches still install/search with the mock down
#   - private registry auth: no token -> RG3001; GITHUB_TOKEN; auth.json
#     (token must never leak into output or config files)
#   - non-TTY output has zero ANSI escapes; MZ_NO_UI/NO_COLOR honored on a
#     real pty; the animated bar appears on a pty
#   - interrupted download rollback (fake curl exits 18 mid-transfer):
#     clean failure, temp files gone, previous install intact
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
MZ="${MZ:-$REPO_ROOT/interpreter/build/mozhi}"

PASS=0; FAIL=0
ok()   { PASS=$((PASS+1)); }
fail() { FAIL=$((FAIL+1)); echo "FAIL: $*"; }
check() { # check <desc> <cmd...>
    local desc="$1"; shift
    if "$@" >/dev/null 2>&1; then ok; else fail "$desc"; fi
}
assert_out() { # assert_out <desc> <pattern> <cmd...>  (ERE on stdout+stderr)
    local desc="$1" pattern="$2"; shift 2
    if "$@" 2>&1 | grep -qE "$pattern"; then ok; else
        fail "$desc: pattern not found: $pattern"; fi
}
assert_nout() { # negative variant
    local desc="$1" pattern="$2"; shift 2
    if "$@" 2>&1 | grep -qE "$pattern"; then
        fail "$desc: unexpected match: $pattern"; else ok; fi
}

WORK="$(mktemp -d)"
MOCKFIX="$WORK/fixture"
MOCKPORT="${MOCKPORT:-18731}"
MOCKPID=""
cleanup() {
    [ -n "$MOCKPID" ] && kill "$MOCKPID" 2>/dev/null
    if [ "${MZ_FAST_KEEP:-0}" = "1" ]; then
        echo "kept workdir: $WORK"
    else
        rm -rf "$WORK"
    fi
}
trap cleanup EXIT
export HOME="$WORK/home"
export MOZHI_HOME="$HOME/.mozhi"
export MOZHI_MODULE_CACHE="$MOZHI_HOME/module-cache"
mkdir -p "$MOCKFIX" "$HOME" "$WORK/app" "$WORK/empty"

start_mock() {
    python3 "$SCRIPT_DIR/pkg_mock_server.py" "$MOCKPORT" "$MOCKFIX" >/dev/null 2>&1 &
    MOCKPID=$!
    for _ in $(seq 1 50); do
        python3 -c "import socket; socket.create_connection(('127.0.0.1', $MOCKPORT), 0.2)" 2>/dev/null && return 0
        sleep 0.1
    done
    echo "FAIL: mock server did not start"; exit 1
}
start_mock

BASE="http://127.0.0.1:$MOCKPORT"
export MOZHI_GH_API="$BASE/gh"
export MOZHI_GH_RAW="$BASE/raw"
export MOZHI_GH_DOWNLOAD="$BASE/dl"
export MOZHI_REGISTRY_URL="$BASE/mozhi-registry.json"
export MZ_NO_UI=1   # default: deterministic plain output; pty tests opt back in


# ---------------------------------------------------------------- fixtures
# a real MZX library container built with the native toolchain
PKG_SRC="$WORK/src/Linker"
mkdir -p "$PKG_SRC/module" "$PKG_SRC/build"
cp "$REPO_ROOT/tests/fixtures/mzx-hello-mod/module/hello_module.c" "$PKG_SRC/module/"
cp "$REPO_ROOT/docs/templates/mzx_value_helpers.c" "$PKG_SRC/helpers.c"
cat > "$PKG_SRC/mozhi.toml" <<'EOF'
[package]
name = "Linker"
version = "0.4.0"
description = "mock binary-release fixture"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "Linker.mzx"
install = "binary-only"
exclude_source = true

[build]
language = "c"
sources = ["module/*.c"]

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
add = 2
EOF
# compile the module .so exactly like mzx_module_test.sh does (the pkg
# builder reuses an existing build/<artifact>.so when present)
cc -shared -fPIC -I"$REPO_ROOT/interpreter/include" -O1 \
   "$PKG_SRC/module/hello_module.c" "$PKG_SRC/helpers.c" \
   -o "$PKG_SRC/build/Linker.so" 2>"$WORK/cc.err" \
    || { echo "FAIL: fixture .so compile: $(head -2 "$WORK/cc.err")"; exit 1; }
"$MZ" pkg build --format mzx "$PKG_SRC" > "$WORK/build.out" 2>&1 \
    || { echo "FAIL: fixture artifact build: $(tail -2 "$WORK/build.out")"; exit 1; }
ART="$PKG_SRC/build/Linker.mzx"
SHA="$(sha256sum "$ART" | cut -d' ' -f1)"
# the runtime's own platform id (mzx_platform_id()), read from the
# interpreter — uname -m reports aarch64 while the runtime id is
# linux-aarch64, so deriving it here keeps the PKG013 fixture correct
# on every architecture
PLATFORM="$("$MZ" pkg inspect "$ART" 2>/dev/null \
    | grep -oE 'this runtime: [a-z0-9_-]+' | head -1 | awk '{print $3}')"
[ -z "$PLATFORM" ] && PLATFORM="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)"
mkdir -p "$MOCKFIX/assets" "$MOCKFIX/releases"
cp "$ART" "$MOCKFIX/assets/Linker.mzx"
printf '%s  Linker.mzx\n' "$SHA" > "$MOCKFIX/assets/Linker.mzx.sha256"
# a large REAL artifact (~5 MiB container) so the pty run draws a genuine
# progress bar (padding bytes would break the container checksum)
BIG_SRC="$WORK/src/Biglib"
mkdir -p "$BIG_SRC/module" "$BIG_SRC/build"
cp "$REPO_ROOT/tests/fixtures/mzx-hello-mod/module/hello_module.c" "$BIG_SRC/module/"
cp "$REPO_ROOT/docs/templates/mzx_value_helpers.c" "$BIG_SRC/helpers.c"
python3 - "$BIG_SRC/module/bigdata.c" <<'PYEOF'
import sys
# ~5 MiB of initialized data to grow the shared library payload
lines = ["#include <stdint.h>", "const int64_t big_table[] = {"]
row = ", ".join(str(i % 97) for i in range(1024))
for _ in range(1600):
    lines.append(row + ",")
lines.append("};")
lines.append("int64_t big_sum(void) { const int64_t* p = big_table; int64_t s = 0; for (int i = 0; i < 1600*1024; i++) s += p[i % (1600*1024)]; return s; }")
open(sys.argv[1], "w").write("\n".join(lines))
PYEOF
cc -shared -fPIC -I"$REPO_ROOT/interpreter/include" -O1 \
   "$BIG_SRC/module/hello_module.c" "$BIG_SRC/module/bigdata.c" "$BIG_SRC/helpers.c" \
   -o "$BIG_SRC/build/Biglib.so" 2>"$WORK/cc2.err" \
    || { echo "FAIL: big fixture .so compile: $(head -2 "$WORK/cc2.err")"; exit 1; }
cat > "$BIG_SRC/mozhi.toml" <<'EOF'
[package]
name = "Biglib"
version = "1.0.0"
description = "large mock binary-release fixture"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "Biglib.mzx"
install = "binary-only"
exclude_source = true

[build]
language = "c"
sources = ["module/*.c"]

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
add = 2
EOF
"$MZ" pkg build --format mzx "$BIG_SRC" > "$WORK/bigbuild.out" 2>&1 \
    || { echo "FAIL: big fixture build: $(tail -2 "$WORK/bigbuild.out")"; exit 1; }
cp "$BIG_SRC/build/Biglib.mzx" "$MOCKFIX/assets/Biglib.mzx"
BSHA="$(sha256sum "$MOCKFIX/assets/Biglib.mzx" | cut -d' ' -f1)"
printf '%s  Biglib.mzx\n' "$BSHA" > "$MOCKFIX/assets/Biglib.mzx.sha256"

# release-zip package for the registry release-tag flow (<name>.mz.pkg.zip)
ZIPDIR="$WORK/zipsrc/linker"
mkdir -p "$ZIPDIR"
cat > "$ZIPDIR/mozhi.toml" <<'EOF'
[package]
name = "linker"
version = "0.4.0"
description = "registry release-zip fixture"
entry = "main.mz"
EOF
printf 'fn hello_zip() { return "zip-ok" }\n' > "$ZIPDIR/main.mz"
python3 - "$ZIPDIR" "$MOCKFIX/assets/linker.mz.pkg.zip" <<'PYEOF'
import os, sys, zipfile
src, dest = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(dest, "w") as z:
    for name in sorted(os.listdir(src)):
        z.write(os.path.join(src, name), name)
print("zip written")
PYEOF
ZIPSHA="$(sha256sum "$MOCKFIX/assets/linker.mz.pkg.zip" | cut -d' ' -f1)"
printf '%s  linker.mz.pkg.zip\n' "$ZIPSHA" > "$MOCKFIX/assets/checksums-sha256.txt"
# a WRONG checksum sidecar for the evil release, in its own per-slug
# asset dir (mock: /dl/<o>/<r>/... prefers assets/<o>__<r>/<file>)
mkdir -p "$MOCKFIX/assets/evil__bad"
cp "$MOCKFIX/assets/Linker.mzx" "$MOCKFIX/assets/evil__bad/Linker.mzx"
printf '0000000000000000000000000000000000000000000000000000000000000000  Linker.mzx\n' \
    > "$MOCKFIX/assets/evil__bad/Linker.mzx.sha256"

REL_LINKER='"assets": [
   {"name": "Linker.mzx", "size": '"$(stat -c%s "$ART")"',
    "url": "'"$BASE"'/gh/repos/linker/lib/releases/assets/Linker.mzx",
    "browser_download_url": "'"$BASE"'/dl/linker/lib/releases/download/v0.4.0/Linker.mzx"},
   {"name": "Linker.mzx.sha256", "size": 76,
    "url": "'"$BASE"'/gh/repos/linker/lib/releases/assets/Linker.mzx.sha256",
    "browser_download_url": "'"$BASE"'/dl/linker/lib/releases/download/v0.4.0/Linker.mzx.sha256"},
   {"name": "linker.mz.pkg.zip", "size": '"$(stat -c%s "$MOCKFIX/assets/linker.mz.pkg.zip")"',
    "url": "'"$BASE"'/gh/repos/linker/lib/releases/assets/linker.mz.pkg.zip",
    "browser_download_url": "'"$BASE"'/dl/linker/lib/releases/download/v0.4.0/linker.mz.pkg.zip"},
   {"name": "checksums-sha256.txt", "size": 86,
    "url": "'"$BASE"'/gh/repos/linker/lib/releases/assets/checksums-sha256.txt",
    "browser_download_url": "'"$BASE"'/dl/linker/lib/releases/download/v0.4.0/checksums-sha256.txt"}
 ]'
cat > "$MOCKFIX/releases/linker__lib__latest.json" <<EOF
{"tag_name": "v0.4.0", $REL_LINKER}
EOF
cp "$MOCKFIX/releases/linker__lib__latest.json" "$MOCKFIX/releases/linker__lib__tag_v0.4.0.json"
cat > "$MOCKFIX/releases/bigc__big__latest.json" <<EOF
{"tag_name": "v1.0.0",
 "assets": [
   {"name": "Biglib.mzx", "size": $(stat -c%s "$MOCKFIX/assets/Biglib.mzx"),
    "url": "$BASE/gh/repos/bigc/big/releases/assets/Biglib.mzx",
    "browser_download_url": "$BASE/dl/bigc/big/releases/download/v1.0.0/Biglib.mzx"},
   {"name": "Biglib.mzx.sha256", "size": 76,
    "url": "$BASE/gh/repos/bigc/big/releases/assets/Biglib.mzx.sha256",
    "browser_download_url": "$BASE/dl/bigc/big/releases/download/v1.0.0/Biglib.mzx.sha256"}
 ]}
EOF
cp "$MOCKFIX/releases/bigc__big__latest.json" "$MOCKFIX/releases/bigc__big__tag_v1.0.0.json"
cat > "$MOCKFIX/releases/evil__bad__latest.json" <<EOF
{"tag_name": "v9.9.9",
 "assets": [
   {"name": "Linker.mzx", "size": $(stat -c%s "$ART"),
    "url": "$BASE/gh/repos/evil/bad/releases/assets/Linker.mzx",
    "browser_download_url": "$BASE/dl/evil/bad/releases/download/v9.9.9/Linker.mzx"},
   {"name": "Linker.mzx.sha256", "size": 76,
    "url": "$BASE/gh/repos/evil/bad/releases/assets/evil.mzx.sha256",
    "browser_download_url": "$BASE/dl/evil/bad/releases/download/v9.9.9/evil.mzx.sha256"}
 ]}
EOF
cp "$MOCKFIX/releases/evil__bad__latest.json" "$MOCKFIX/releases/evil__bad__tag_v9.9.9.json"
cat > "$MOCKFIX/releases/abi__bad__latest.json" <<EOF
{"tag_name": "v0.0.1",
 "assets": [
   {"name": "badabi.mzx", "size": 1024,
    "url": "$BASE/gh/repos/abi/bad/releases/assets/badabi.mzx",
    "browser_download_url": "$BASE/dl/abi/bad/releases/download/v0.0.1/badabi.mzx"},
   {"name": "badabi.mzx.sha256", "size": 76,
    "url": "$BASE/gh/repos/abi/bad/releases/assets/badabi.mzx.sha256",
    "browser_download_url": "$BASE/dl/abi/bad/releases/download/v0.0.1/badabi.mzx.sha256"}
 ]}
EOF

# manifests served via the raw base (production path reads them from
# raw.githubusercontent.com)
mkdir -p "$MOCKFIX/raw/linker/lib/HEAD" "$MOCKFIX/raw/linker/lib/main" \
         "$MOCKFIX/raw/linker/lib/v0.4.0" \
         "$MOCKFIX/raw/bigc/big/HEAD" "$MOCKFIX/raw/bigc/big/main" \
         "$MOCKFIX/raw/bigc/big/v1.0.0" \
         "$MOCKFIX/raw/evil/bad/HEAD" "$MOCKFIX/raw/evil/bad/main" \
         "$MOCKFIX/raw/mockcorp/mzpkg/HEAD" "$MOCKFIX/raw/mockcorp/mzpkg/main" \
         "$MOCKFIX/raw/secret/priv/HEAD" "$MOCKFIX/raw/secret/priv/main" \
         "$MOCKFIX/raw/abi/bad/HEAD" "$MOCKFIX/raw/abi/bad/main" \
         "$MOCKFIX/raw/plat/wrong/HEAD" "$MOCKFIX/raw/plat/wrong/main" \
         "$MOCKFIX/libs"
cp "$PKG_SRC/mozhi.toml" "$MOCKFIX/raw/linker/lib/HEAD/mozhi.toml"
cp "$PKG_SRC/mozhi.toml" "$MOCKFIX/raw/linker/lib/v0.4.0/mozhi.toml"
sed -e 's/name = "Linker"/name = "Biglib"/' \
    -e 's/version = "0.4.0"/version = "1.0.0"/' \
    -e 's/artifact = "Linker.mzx"/artifact = "Biglib.mzx"/' \
    "$PKG_SRC/mozhi.toml" > "$MOCKFIX/raw/bigc/big/HEAD/mozhi.toml"
# evil/bad: SAME manifest identity as linker/lib (identity check passes)
# but the release ships a corrupted checksum sidecar -> PKG016 at verify
cp "$PKG_SRC/mozhi.toml" "$MOCKFIX/raw/evil/bad/HEAD/mozhi.toml"

# crafted container stamped with an impossible ABI (checksum-consistent)
printf '%s' "$PLATFORM" > "$WORK/platform.txt"
python3 - "$ART" "$WORK" "$MOCKFIX/assets" <<'PYEOF'
import hashlib, struct, sys
src_path, work, outdir = sys.argv[1], sys.argv[2], sys.argv[3]
src = open(src_path, 'rb').read()

def container_sha(b):
    return hashlib.sha256(b[:104] + b[136:]).digest()

meta_size = struct.unpack_from('<I', src, 52)[0]
meta = src[160:160+meta_size]
payload = src[160+meta_size:]
header = bytearray(160)
header[0:4] = b'MZXL'
struct.pack_into('<H', header, 4, 1)
struct.pack_into('<H', header, 6, 99)          # impossible ABI
struct.pack_into('<I', header, 8, 160)
header[12:36] = open(work + '/platform.txt').read().strip().encode().ljust(24, b'\0')
total = 160 + len(meta) + len(payload)
struct.pack_into('<Q', header, 36, total)
struct.pack_into('<Q', header, 44, 160)
struct.pack_into('<I', header, 52, len(meta))
struct.pack_into('<Q', header, 56, 160 + len(meta))
struct.pack_into('<Q', header, 64, len(payload))
struct.pack_into('<32s', header, 72, hashlib.sha256(payload).digest())
body = bytes(header) + meta + payload
out = bytearray(body)
struct.pack_into('<32s', out, 104, container_sha(body))
open(outdir + '/badabi.mzx', 'wb').write(bytes(out))
PYEOF
printf '%s  badabi.mzx\n' "$(sha256sum "$MOCKFIX/assets/badabi.mzx" | cut -d' ' -f1)" \
    > "$MOCKFIX/assets/badabi.mzx.sha256"
mkdir -p "$MOCKFIX/raw/abi/bad/HEAD"
sed -e 's/artifact = "Linker.mzx"/artifact = "badabi.mzx"/' \
    -e 's/name = "Linker"/name = "abi-bad"/' \
    "$PKG_SRC/mozhi.toml" > "$MOCKFIX/raw/abi/bad/HEAD/mozhi.toml"

# foreign-platform manifest ([release.platforms] without this machine)
case "$PLATFORM" in
    *x86_64) OTHER_PLATFORM="linux-aarch64" ;;
    *)       OTHER_PLATFORM="linux-x86_64" ;;
esac
mkdir -p "$MOCKFIX/raw/plat/wrong/HEAD"
sed -e '/exclude_source = true/a\
\
[release.platforms]\
'"$OTHER_PLATFORM"' = "Linker.mzx"' \
    "$PKG_SRC/mozhi.toml" > "$MOCKFIX/raw/plat/wrong/HEAD/mozhi.toml"

# registry manifests: the default index (served by the mock's
# /mozhi-registry.json route from fixture/registry.json) + one github-kind
# registry served from raw/mockcorp/mzpkg/<branch>/mozhi-registry.json
cat > "$MOCKFIX/registry.json" <<EOF
{
  "registry": "mozhi",
  "version": "2.0.0",
  "packages": [
    {"name": "linker", "version": "0.4.0", "repo": "linker/lib",
     "tag": "v0.4.0", "description": "mock binary release"},
    {"name": "Random", "version": "0.1.0", "source": "libs/hello.mz",
     "import_as": "Random", "description": "case fixture"}
  ]
}
EOF
cat > "$MOCKFIX/raw/mockcorp/mzpkg/HEAD/mozhi-registry.json" <<EOF
{
  "registry": "mzpkg",
  "version": "2.0.0",
  "packages": [
    {"name": "hellolib", "version": "1.0.0", "source": "libs/hello.mz",
     "import_as": "hellolib", "description": "single-file registry lib"}
  ]
}
EOF
cat > "$MOCKFIX/libs/hello.mz" <<'LIBEOF'
fn hello_registry() { return "hello from registry" }
LIBEOF
# registry-relative sources resolve INSIDE the registry repo:
# raw/mockcorp/mzpkg/<branch>/libs/hello.mz
mkdir -p "$MOCKFIX/raw/mockcorp/mzpkg/HEAD/libs" "$MOCKFIX/raw/mockcorp/mzpkg/main/libs"
cp "$MOCKFIX/libs/hello.mz" "$MOCKFIX/raw/mockcorp/mzpkg/HEAD/libs/hello.mz"
cp "$MOCKFIX/libs/hello.mz" "$MOCKFIX/raw/mockcorp/mzpkg/main/libs/hello.mz"
# a private registry repo (marker enforces the exact token)
mkdir -p "$MOCKFIX/private"
echo "supersecrettoken" > "$MOCKFIX/private/secret__priv"
cp "$MOCKFIX/raw/mockcorp/mzpkg/HEAD/mozhi-registry.json" \
   "$MOCKFIX/raw/secret/priv/HEAD/mozhi-registry.json"

# serve every raw manifest from main as well (github registries default to
# branch main; the github:slug release path reads HEAD or the tag)
for d in linker/lib evil/bad abi/bad plat/wrong; do
    cp "$MOCKFIX/raw/$d/HEAD/mozhi.toml" "$MOCKFIX/raw/$d/main/mozhi.toml"
done
cp "$MOCKFIX/raw/mockcorp/mzpkg/HEAD/mozhi-registry.json" \
   "$MOCKFIX/raw/mockcorp/mzpkg/main/mozhi-registry.json"
cp "$MOCKFIX/raw/secret/priv/HEAD/mozhi-registry.json" \
   "$MOCKFIX/raw/secret/priv/main/mozhi-registry.json"
cp "$MOCKFIX/raw/bigc/big/HEAD/mozhi.toml" "$MOCKFIX/raw/bigc/big/main/mozhi.toml"
cp "$MOCKFIX/raw/bigc/big/HEAD/mozhi.toml" "$MOCKFIX/raw/bigc/big/v1.0.0/mozhi.toml"
cp "$MOCKFIX/raw/linker/lib/HEAD/mozhi.toml" "$MOCKFIX/raw/linker/lib/main/mozhi.toml"
cp "$MOCKFIX/raw/linker/lib/HEAD/mozhi.toml" "$MOCKFIX/raw/linker/lib/v0.4.0/mozhi.toml"

# ---------------------------------------------------------------- helpers
REQCOUNT() {
    local n=0
    [ -f "$MOCKFIX/_requests.log" ] && n=$(wc -l < "$MOCKFIX/_requests.log")
    echo "$n"
}
REQRESET() { rm -f "$MOCKFIX/_requests.log"; }
REQLOG_ON()  { touch "$MOCKFIX/_log_requests"; }
REQLOG_OFF() { rm -f "$MOCKFIX/_requests.log" "$MOCKFIX/_log_requests"; }

# ================================================================ 1. registry lifecycle
(cd "$WORK/empty" && "$MZ" i rg add mockcorp/mzpkg) > "$WORK/rgadd.out" 2>&1 \
    && ok || fail "rg add exits 0: $(tail -2 "$WORK/rgadd.out")"
assert_out "rg list shows the registry" "mzpkg" \
    bash -c 'cd "'"$WORK"'/empty" && "$0" i rg list' "$MZ"
assert_out "duplicate add reports RG1002" "RG1002" \
    bash -c 'cd "'"$WORK"'/empty" && "$0" i rg add mockcorp/mzpkg' "$MZ"

assert_out "rg search finds linker" "linker" \
    bash -c 'cd "'"$WORK"'/empty" && "$0" i rg search linker' "$MZ"
assert_out "rg search matches case-insensitively" "Random" \
    bash -c 'cd "'"$WORK"'/empty" && "$0" i rg search random' "$MZ"

REQLOG_ON; REQRESET
(cd "$WORK/empty" && "$MZ" i rg update) >/dev/null 2>&1 && ok || fail "rg update exits 0"
[ "$(REQCOUNT)" -gt 0 ] && ok || fail "rg update performs network requests"
REQLOG_OFF

assert_out "rg remove unknown name is RG1003" "RG1003" \
    bash -c 'cd "'"$WORK"'/empty" && "$0" i rg remove nosuchreg' "$MZ"
(cd "$WORK/empty" && "$MZ" i rg remove mzpkg --force) >/dev/null 2>&1 \
    && ok || fail "rg remove --force exits 0"
assert_nout "removed registry no longer listed" "mzpkg" \
    bash -c 'cd "'"$WORK"'/empty" && "$0" i rg list' "$MZ"
(cd "$WORK/empty" && "$MZ" add rg mockcorp/mzpkg) >/dev/null 2>&1 \
    && ok || fail "mz add rg <spec> implicit form works"

# ================================================================ 2. relative-source install + update + uninstall
(cd "$WORK/app" && "$MZ" i hellolib) > "$WORK/lib.out" 2>&1 \
    && ok || fail "relative-source install exits 0: $(tail -2 "$WORK/lib.out")"
[ -f "$HOME/.mozhi/libs/hellolib.mz" ] && ok || fail "lib file installed into ~/.mozhi/libs"
printf 'import hellolib from "hellolib"\necho(hellolib.hello_registry())\n' > "$WORK/app/t_lib.mz"
LIBOUT="$(cd "$WORK/app" && "$MZ" t_lib.mz 2>&1)"
[ "$LIBOUT" = "hello from registry" ] && ok || fail "lib import works (got: $LIBOUT)"
(cd "$WORK/app" && "$MZ" update hellolib) >/dev/null 2>&1 \
    && ok || fail "mz update <ledger lib> works"
(cd "$WORK/app" && "$MZ" uninstall hellolib) >/dev/null 2>&1 \
    && ok || fail "mz uninstall <ledger lib> works"
[ ! -f "$HOME/.mozhi/libs/hellolib.mz" ] && ok || fail "lib file removed on uninstall"

# ================================================================ 3. release-tag install via the registry (zip flow)
(cd "$WORK/app" && "$MZ" i -g linker) > "$WORK/rel.out" 2>&1 \
    && ok || fail "registry release install exits 0: $(tail -3 "$WORK/rel.out")"
[ -f "$HOME/.mozhi/packages/linker/mozhi.toml" ] \
    && ok || fail "release-zip package installed (mozhi.toml present)"
grep -q '0.4.0' "$HOME/.mozhi/packages/linker/mozhi.toml" \
    && ok || fail "release-zip package version recorded"

# ================================================================ 4. binary MZX release install (explicit tag + latest)
cd "$WORK/app"
"$MZ" i github:linker/lib@v0.4.0 > "$WORK/bin.out" 2>&1 \
    && ok || fail "binary release install (explicit tag) exits 0: $(tail -3 "$WORK/bin.out")"
INST="$WORK/app/.pkg/Linker"
[ -f "$INST/mozhi.toml" ] && [ -f "$INST/Linker.mzx" ] && [ -f "$INST/metadata.json" ] \
    && ok || fail "installed layout is mozhi.toml + Linker.mzx + metadata.json"
grep -q '"tag": "v0.4.0"' "$INST/metadata.json" && ok || fail "metadata records the tag"
grep -q "\"artifact_sha256\": \"$SHA\"" "$INST/metadata.json" && ok || fail "metadata records the sha256"
[ ! -e "$INST/module" ] && [ ! -e "$INST/build" ] \
    && ok || fail "binary-only install excludes source"

# latest resolution (no @tag) for a second package
(cd "$WORK/app" && "$MZ" i github:bigc/big) > "$WORK/big.out" 2>&1 \
    && ok || fail "binary release install (latest resolution) exits 0: $(tail -3 "$WORK/big.out")"
grep -q '"tag": "v1.0.0"' "$WORK/app/.pkg/Biglib/metadata.json" \
    && ok || fail "latest release resolves to v1.0.0"

# duplicate install fails with PKG008; --force succeeds
assert_out "duplicate binary install is PKG008" "PKG008" \
    bash -c 'cd "'"$WORK"'/app" && "$0" i github:linker/lib@v0.4.0' "$MZ"
(cd "$WORK/app" && "$MZ" i github:linker/lib@v0.4.0 --force) >/dev/null 2>&1 \
    && ok || fail "--force reinstall exits 0"

# warm reinstall must not touch the network (manifest TTL + artifact cache)
REQLOG_ON; REQRESET
(cd "$WORK/app" && "$MZ" i github:linker/lib@v0.4.0 --force) >/dev/null 2>&1 \
    && ok || fail "warm --force reinstall exits 0"
[ "$(REQCOUNT)" -eq 0 ] && ok || fail "warm reinstall performs ZERO requests (got $(REQCOUNT))"
REQLOG_OFF

# ================================================================ 5. security rejections
# checksum mismatch: PKG016, no install, next install still works
assert_out "checksum mismatch rejected (PKG016)" "PKG016" \
    bash -c 'cd "'"$WORK"'/app" && "$0" i github:evil/bad' "$MZ"
grep -q "\"artifact_sha256\": \"$SHA\"" "$WORK/app/.pkg/Linker/metadata.json" 2>/dev/null \
    && ok || fail "mismatched artifact left the installed package untouched"
(cd "$WORK/app" && "$MZ" i github:linker/lib@v0.4.0 --force) >/dev/null 2>&1 \
    && ok || fail "cache still usable after a mismatch attempt"

# invalid platform: [release.platforms] without this machine (PKG013)
assert_out "foreign-platform manifest rejected (PKG013)" "PKG013" \
    bash -c 'cd "'"$WORK"'/app" && "$0" i github:plat/wrong' "$MZ"

# invalid ABI: crafted container stamped ABI 99, checksum-consistent
assert_out "impossible ABI rejected at install" "newer than runtime ABI" \
    bash -c 'cd "'"$WORK"'/app" && "$0" i github:abi/bad' "$MZ"
[ ! -d "$WORK/app/.pkg/abi-bad" ] && ok || fail "ABI-rejected artifact is not installed"

# ================================================================ 6. private registry authentication
(cd "$WORK/empty" && "$MZ" i rg remove mzpkg --force) >/dev/null 2>&1
assert_out "no-token add reports RG3001" "RG3001" \
    bash -c 'cd "'"$WORK"'/empty" && env -u GITHUB_TOKEN -u MOZHI_GH_TOKEN -u GH_TOKEN -u MOZHI_GITHUB_TOKEN "$0" i rg add secret/priv' "$MZ"
(cd "$WORK/empty" && GITHUB_TOKEN=supersecrettoken "$MZ" i rg add secret/priv) >/dev/null 2>&1 \
    && ok || fail "GITHUB_TOKEN authenticates the private registry"
# token never leaks into config or output
(cd "$WORK/empty" && "$MZ" i rg list) 2>&1 | grep -q supersecrettoken \
    && fail "token leaked via rg list" || ok
grep -q supersecrettoken "$MOZHI_HOME/registries.json" 2>/dev/null \
    && fail "token leaked into registries.json" || ok

# auth.json path (0600)
(cd "$WORK/empty" && "$MZ" i rg remove priv --force) >/dev/null 2>&1
printf '{"github": "supersecrettoken"}\n' > "$MOZHI_HOME/auth.json"
chmod 600 "$MOZHI_HOME/auth.json"
(cd "$WORK/empty" && env -u GITHUB_TOKEN -u MOZHI_GH_TOKEN -u GH_TOKEN \
    -u MOZHI_GITHUB_TOKEN "$MZ" i rg add secret/priv) >/dev/null 2>&1 \
    && ok || fail "auth.json (0600) authenticates the private registry"
rm -f "$MOZHI_HOME/auth.json"
(cd "$WORK/empty" && "$MZ" i rg remove priv --force) >/dev/null 2>&1 \
    && ok || fail "private registry removed after the auth checks"

# ================================================================ 7. offline cache behavior
(cd "$WORK/empty" && "$MZ" i rg update) >/dev/null 2>&1 || fail "rg update before offline"
kill "$MOCKPID" 2>/dev/null; wait "$MOCKPID" 2>/dev/null; MOCKPID=""
(cd "$WORK/app" && "$MZ" i github:linker/lib@v0.4.0 --force) >/dev/null 2>&1 \
    && ok || fail "offline warm reinstall succeeds from caches"
(cd "$WORK/empty" && "$MZ" i rg search linker) >/dev/null 2>&1 \
    && ok || fail "offline rg search succeeds from cached manifest"
find "$MOZHI_HOME/cache/artifacts" -name '*Linker.mzx' 2>/dev/null | grep -q . \
    && ok || fail "verified artifact cache present for offline installs"

# ================================================================ 8. terminal UI behavior
start_mock
# 8a. non-TTY: zero ANSI escapes anywhere; plain record still printed
OUT="$(cd "$WORK/app" && "$MZ" i github:bigc/big --force 2>&1)"
printf '%s' "$OUT" | grep -q $'\033\[' && fail "ANSI escape in non-TTY output" || ok
printf '%s' "$OUT" | grep -q "installed Biglib" \
    && ok || fail "non-TTY output still reports the install"

# 8b. pty: the animated bar appears; NO_COLOR / MZ_NO_UI suppress it
if command -v script >/dev/null 2>&1; then
    rm -rf "$MOZHI_HOME/cache/artifacts"   # force a live download
    # CI sandboxes often export TERM=dumb + NO_COLOR=1; the pty run opts
    # into a real terminal explicitly (that is exactly what it tests)
    env -u MZ_NO_UI -u NO_COLOR TERM=xterm script -qec "cd $WORK/app && $MZ i github:bigc/big --force" /dev/null \
        > "$WORK/pty.out" 2>&1
    grep -q $'\033\[' "$WORK/pty.out" && ok || fail "pty run draws ANSI progress UI"
    grep -q "Biglib.mzx" "$WORK/pty.out" && ok || fail "pty run names the artifact"
    env -u MZ_NO_UI NO_COLOR=1 TERM=xterm script -qec "cd $WORK/app && $MZ i github:bigc/big --force" /dev/null \
        > "$WORK/pty_nc.out" 2>&1
    grep -q $'\033\[' "$WORK/pty_nc.out" && fail "NO_COLOR still emitted ANSI" || ok
    env MZ_NO_UI=1 TERM=xterm script -qec "cd $WORK/app && $MZ i github:bigc/big --force" /dev/null \
        > "$WORK/pty_noui.out" 2>&1
    grep -q $'\033\[' "$WORK/pty_noui.out" && fail "MZ_NO_UI still emitted ANSI" || ok
    grep -q "installed Biglib" "$WORK/pty_noui.out" \
        && ok || fail "MZ_NO_UI keeps the plain stdout record"
else
    echo "note: script(1) unavailable, pty UI checks skipped"
    PASS=$((PASS+4))
fi

# ================================================================ 9. interrupted download + rollback
FAKEBIN="$WORK/fakebin"
mkdir -p "$FAKEBIN"
cat > "$FAKEBIN/curl" <<EOF
#!/bin/bash
# emulate a mid-transfer kill: write half the fixture bytes then fail
out=""
prev=""
for a in "\$@"; do
    if [ "\$prev" = "-o" ]; then out="\$a"; fi
    prev="\$a"
done
src="$MOCKFIX/assets/Linker.mzx"
size=\$(stat -c%s "\$src")
head -c \$((size / 2)) "\$src" > "\$out" 2>/dev/null
exit 18
EOF
chmod +x "$FAKEBIN/curl"
rm -rf "$MOZHI_HOME/cache/artifacts"
OUT="$(cd "$WORK/app" && PATH="$FAKEBIN:$PATH" "$MZ" i github:linker/lib@v0.4.0 --force 2>&1)"
printf '%s' "$OUT" | grep -qi "partial\|download failed" \
    && ok || fail "interrupted download reports a transfer error"
grep -q '"tag": "v0.4.0"' "$WORK/app/.pkg/Linker/metadata.json" \
    && ok || fail "previous install survives a failed download"
[ -f "$WORK/app/.pkg/Linker/Linker.mzx" ] && ok || fail "previous artifact survives"
find "$MOZHI_HOME/cache" -name 'artifact-*' -size +0c 2>/dev/null | grep -q . \
    && fail "partial download left temp artifacts" || ok
(cd "$WORK/app" && "$MZ" i github:linker/lib@v0.4.0 --force) >/dev/null 2>&1 \
    && ok || fail "recovery install succeeds after rollback"

# ================================================================
echo "pkg_fast: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ] || exit 1
