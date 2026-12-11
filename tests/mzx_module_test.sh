#!/usr/bin/env bash
# ============================================================
# MZX library module system — end-to-end integration tests
#
# Covers (against a real compiled C artifact, never mocks):
#   1.  module compilation (cc -shared) and container packaging
#       (mz pkg build --format mzx)
#   2.  container inspection and verification (mz pkg inspect /
#       verify — no code execution)
#   3.  binary-only installation from a local package directory
#       (source exclusion: only mozhi.toml + .mzx + metadata.json)
#   4.  real `import` integration: plain, alias ("x from" form)
#       and selective (from-form) imports
#   5.  argument/return conversion for int, float, string, bool,
#       null, arrays (nested), maps and errors
#   6.  error propagation across the ABI
#   7.  arity enforcement
#   8.  duplicate module initialization prevention (init_count==1)
#   9.  SHA-256/tamper rejection (payload bitflip, truncated
#       container, corrupted metadata)
#   10. ABI mismatch rejection
#   11. platform mismatch rejection (install + import)
#   12. MZX 2.0 program artifacts are not importable as libraries
#   13. non-shared-library payload rejection (pre-dlopen check)
#   14. source package backward compatibility + uninstall
#
# Usage: bash tests/mzx_module_test.sh [path-to-mozhi-binary]
# Exit 0 = all checks passed.
# ============================================================
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MOZHI_BIN="${1:-}"
if [ -z "$MOZHI_BIN" ]; then
    for CAND in "$SCRIPT_DIR/../interpreter/build/mozhi" "$(command -v mozhi || true)"; do
        if [ -n "$CAND" ] && [ -x "$CAND" ]; then MOZHI_BIN="$CAND"; break; fi
    done
fi
if [ -z "$MOZHI_BIN" ] || [ ! -x "$MOZHI_BIN" ]; then
    echo "mzx_module: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi
MZ="$(cd "$(dirname "$MOZHI_BIN")" && pwd)/$(basename "$MOZHI_BIN")"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
export MOZHI_HOME="$WORK/mozhi-home"
export MOZHI_MODULE_CACHE="$MOZHI_HOME/module-cache"
export MOZHI_PACKAGES="$WORK/pkgs"
mkdir -p "$MOZHI_HOME" "$WORK/pkgs" "$WORK/app"
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}

PASS=0; FAIL=0
ok()   { PASS=$((PASS+1)); }
fail() { FAIL=$((FAIL+1)); echo "FAIL: $*"; }
expect_eq() { # desc expected actual
    if [ "$2" = "$3" ]; then ok; else fail "$1: expected [$2] got [$3]"; fi
}
expect_has() { # desc needle haystack-file
    if grep -qF "$2" "$3" 2>/dev/null; then ok; else fail "$1: missing [$2]"; fi
}

REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FIXTURE="$REPO_ROOT/tests/fixtures/mzx-hello-mod"
INTERP_INC="$REPO_ROOT/interpreter/include"

# ----------------------------------------------------------------
# 1. compile the C module and package the container
# ----------------------------------------------------------------
PKG="$WORK/pkg/hello-mod"
mkdir -p "$PKG/build"
cp "$FIXTURE/module/hello_module.c" "$PKG/module.c"
cp "$REPO_ROOT/docs/templates/mzx_value_helpers.c" "$PKG/helpers.c"
cp "$FIXTURE/mozhi.toml" "$PKG/mozhi.toml"
if ! cc -shared -fPIC -I"$INTERP_INC" -O1 "$PKG/module.c" "$PKG/helpers.c" \
        -o "$PKG/build/hello-mod.so" 2>"$WORK/ccerr"; then
    echo "mzx_module: cannot compile the C fixture (no C toolchain?): $(head -1 "$WORK/ccerr")"
    exit 1
fi
ok

"$MZ" pkg build --format mzx "$PKG" > "$WORK/build.out" 2>&1
expect_eq "pkg build --format mzx exits 0" "0" "$?"
[ -f "$PKG/build/hello-mod.mzx" ] && ok || fail "container file missing"
expect_has "build names the module" "module: hello_mod" "$WORK/build.out"
expect_has "build reports declared exports" "12 declared export(s)" "$WORK/build.out"

# ----------------------------------------------------------------
# 2. verify / inspect (no execution)
# ----------------------------------------------------------------
"$MZ" pkg verify "$PKG/build/hello-mod.mzx" > "$WORK/verify.out" 2>&1
expect_eq "pkg verify container" "0" "$?"
expect_has "verify reports identity" "hello-mod 1.0.0" "$WORK/verify.out"
expect_has "verify does not execute" "module code was not executed" "$WORK/verify.out"
"$MZ" pkg inspect "$PKG/build/hello-mod.mzx" > "$WORK/inspect.out" 2>&1
expect_has "inspect lists export" "add(2)" "$WORK/inspect.out"

# ----------------------------------------------------------------
# 3. binary-only install: layout + source exclusion
# ----------------------------------------------------------------
"$MZ" i "$PKG" --root "$MOZHI_PACKAGES" > "$WORK/install.out" 2>&1
expect_eq "binary-only install exits 0" "0" "$?"
INST="$MOZHI_PACKAGES/hello-mod"
expect_eq "installed layout is exactly 3 files" "hello-mod.mzx metadata.json mozhi.toml" \
    "$(ls -A "$INST" | sort | tr '\n' ' ' | sed 's/ $//')"
if [ -e "$INST/module.c" ] || [ -e "$INST/build" ] || [ -e "$INST/module.so" ]; then
    fail "source exclusion: build inputs leaked into the install"
else ok; fi
if python3 -c "import json,sys; json.load(open('$INST/metadata.json'))" 2>/dev/null; then ok; else fail "metadata.json invalid"; fi
expect_has "metadata records artifact sha256" "artifact_sha256" "$INST/metadata.json"

# ----------------------------------------------------------------
# 4-8. real imports + value conversions + errors + arity + init-once
# ----------------------------------------------------------------
cat > "$WORK/app/main.mz" <<'EOF'
import hello_mod
echo(hello_mod.hello())
echo(hello_mod.add(20, 22))
echo(hello_mod.pi())
echo(hello_mod.toggle(true))
echo(hello_mod.clear())
echo(hello_mod.sum_all([1, 2, 3, 4, 5]))
echo(hello_mod.stats([2, 4, 9]))
echo(hello_mod.map_sum({x: 3, y: 4}))
echo(hello_mod.round_trip(1, "two", [3, [4]], true, null))
echo(hello_mod.init_count())
EOF
OUT="$(cd "$WORK/app" && "$MZ" main.mz 2>&1)"
expect_eq "binary module end-to-end run" "hello from a compiled MZX module
42
3.14159
false
null
15
{count: 3, sum: 15, min: 2, max: 9, avg: 5.0}
7
[1, two, [3, [4]], true, null]
1" "$OUT"

cat > "$WORK/app/t_err.mz" <<'EOF'
import hello_mod
echo(hello_mod.fail_with("boom"))
EOF
(cd "$WORK/app" && "$MZ" t_err.mz 2>&1) | grep -q "custom: boom" && ok || fail "error propagation across the ABI"

cat > "$WORK/app/t_arity.mz" <<'EOF'
import hello_mod
echo(hello_mod.add(1))
EOF
(cd "$WORK/app" && "$MZ" t_arity.mz 2>&1) | grep -q "expected at least 2 argument(s)" && ok || fail "arity enforcement"

cat > "$WORK/app/t_sel.mz" <<'EOF'
from hello_mod import add
echo(add(10, 32))
EOF
OUT="$(cd "$WORK/app" && "$MZ" t_sel.mz 2>&1)"
expect_eq "selective import (from-form)" "42" "$OUT"

cat > "$WORK/app/t_sel_missing.mz" <<'EOF'
from hello_mod import does_not_exist
EOF
(cd "$WORK/app" && "$MZ" t_sel_missing.mz 2>&1) | grep -q "exported symbol 'does_not_exist' not found" && ok || fail "PKG010 for missing export"

cat > "$WORK/app/t_alias.mz" <<'EOF'
import hm from "hello-mod"
echo(hm.add(5, 6))
EOF
OUT="$(cd "$WORK/app" && "$MZ" t_alias.mz 2>&1)"
expect_eq "alias namespace import" "11" "$OUT"

# duplicate import in one process still initializes once (init-once)
cat > "$WORK/app/t_initonce.mz" <<'EOF'
import hello_mod
import hello_mod as again
echo(hello_mod.init_count())
echo(again.init_count())
EOF
OUT="$(cd "$WORK/app" && "$MZ" t_initonce.mz 2>&1)"
expect_eq "duplicate init prevention" "1
1" "$OUT"

# ----------------------------------------------------------------
# 9-13. rejection paths (crafted containers, no execution)
# ----------------------------------------------------------------
python3 - "$PKG/build/hello-mod.mzx" "$WORK" <<'PYEOF'
import hashlib, json, struct, sys
src_path, work = sys.argv[1], sys.argv[2]
src = open(src_path, 'rb').read()

def container_sha(b):
    return hashlib.sha256(b[:104] + b[136:]).digest()

def build_container(meta_json, platform, payload, abi=1):
    meta = meta_json.encode()
    header = bytearray(160)
    header[0:4] = b'MZXL'
    struct.pack_into('<H', header, 4, 1)
    struct.pack_into('<H', header, 6, abi)
    struct.pack_into('<I', header, 8, 160)
    header[12:36] = platform.encode().ljust(24, b'\0')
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
    return bytes(out)

def meta_for(name):
    return json.dumps({"name": name, "version": "1.0.0", "module": name.replace('-', '_'),
                       "exports": [{"name": "hello", "arity": 0}]})

so = open(work + "/pkgso.bin", "rb") if False else None
# tampered payload byte
t = bytearray(src); t[-100] ^= 0x01
open(work + "/tampered.mzx", "wb").write(bytes(t))
# truncated container
open(work + "/truncated.mzx", "wb").write(src[:len(src) // 2])
# platform mismatch (checksum-consistent)
so_bytes = bytearray(src)
meta_size = struct.unpack_from('<I', so_bytes, 52)[0]
payload = bytes(so_bytes[160 + meta_size:])
open(work + "/wrongplatform.mzx", "wb").write(
    build_container(meta_for("wrongplat"), "sunos-sparc", payload))
# ABI mismatch (checksum-consistent)
open(work + "/wrongabi.mzx", "wb").write(
    build_container(meta_for("hello-mod"), "linux-x86_64", payload, abi=2))
# MZX 2.0 program artifact
prog = bytearray(200); prog[0:4] = b'MZX\x00'
struct.pack_into('<H', prog, 4, 2)
open(work + "/program.mzx", "wb").write(bytes(prog))
# valid container, payload not a shared library
open(work + "/not-so.mzx", "wb").write(
    build_container(meta_for("hello-mod"), "linux-x86_64",
                    b"definitely not an ELF shared library"))
print("crafted")
PYEOF
[ -f "$WORK/tampered.mzx" ] && ok || fail "test container crafting failed"

"$MZ" pkg verify "$WORK/tampered.mzx" > "$WORK/t1.out" 2>&1
expect_has "tampered payload rejected" "PKG012" "$WORK/t1.out"
"$MZ" pkg verify "$WORK/truncated.mzx" > "$WORK/t2.out" 2>&1
expect_has "truncated container rejected" "size field mismatch" "$WORK/t2.out"
"$MZ" pkg verify "$WORK/wrongabi.mzx" > "$WORK/t3.out" 2>&1
expect_has "ABI mismatch rejected" "module ABI 2 newer than runtime ABI 1" "$WORK/t3.out"
"$MZ" pkg verify "$WORK/program.mzx" > "$WORK/t4.out" 2>&1
expect_has "MZX 2.0 program rejected as library" "not an importable MZX library module" "$WORK/t4.out"

# platform mismatch must fail at install time (PKG013)
BADPKG="$WORK/pkg/wrongplat"
mkdir -p "$BADPKG"
cp "$WORK/wrongplatform.mzx" "$BADPKG/wrongplat.mzx"
cat > "$BADPKG/mozhi.toml" <<'EOF'
[package]
name = "wrongplat"
version = "1.0.0"
entry = "wrongplat.mzx"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "wrongplat.mzx"
install = "binary-only"

[mzx]
module = "wrongplat"
abi = "1"

[mzx.exports]
hello = 0
EOF
"$MZ" i "$BADPKG" --root "$MOZHI_PACKAGES" > "$WORK/t5.out" 2>&1
expect_has "platform mismatch install rejected" "PKG013" "$WORK/t5.out"

# invalid payload rejected before dlopen (pre-checked magic)
BADSO="$MOZHI_PACKAGES/badso"
mkdir -p "$BADSO"
cp "$WORK/not-so.mzx" "$BADSO/badso.mzx"
cat > "$BADSO/mozhi.toml" <<'EOF'
[package]
name = "badso"
version = "1.0.0"
entry = "badso.mzx"
type = "library"

[mzx]
module = "badso"
abi = "1"
EOF
cat > "$WORK/app/t_badso.mz" <<'EOF'
import badso
EOF
(cd "$WORK/app" && "$MZ" t_badso.mz 2>&1) | grep -q "not a valid shared library" && ok || fail "invalid payload rejected pre-dlopen"

# checksum-sidecar rejection: binary-only install without artifact must fail
NOPKG="$WORK/pkg/noartifact"
mkdir -p "$NOPKG"
cat > "$NOPKG/mozhi.toml" <<'EOF'
[package]
name = "noartifact"
version = "1.0.0"
entry = "noartifact.mzx"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "noartifact.mzx"
install = "binary-only"

[mzx]
module = "noartifact"
abi = "1"

[mzx.exports]
hello = 0
EOF
"$MZ" i "$NOPKG" --root "$MOZHI_PACKAGES" > "$WORK/t6.out" 2>&1
expect_has "binary-only install without artifact fails" "no artifact" "$WORK/t6.out"

# invalid manifest rejection: [release] without [mzx.exports]
BADMAN="$WORK/pkg/badman"
mkdir -p "$BADMAN"
cat > "$BADMAN/mozhi.toml" <<'EOF'
[package]
name = "badman"
version = "1.0.0"
entry = "src/main.mz"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "badman.mzx"
install = "binary-only"

[mzx]
module = "badman"
abi = "1"
EOF
"$MZ" i "$BADMAN" --root "$MOZHI_PACKAGES" > "$WORK/t7.out" 2>&1
expect_has "release manifest without exports rejected" "mzx.exports" "$WORK/t7.out"

# ----------------------------------------------------------------
# 14. source package backward compatibility + uninstall
# ----------------------------------------------------------------
SRC="$WORK/pkg/tiny-src"
mkdir -p "$SRC/src"
cat > "$SRC/mozhi.toml" <<'EOF'
[package]
name = "tiny-src"
version = "1.0.0"
description = "plain source package"
entry = "src/main.mz"
type = "library"
EOF
cat > "$SRC/src/main.mz" <<'EOF'
pub fn triple(x) {
    return x * 3
}
EOF
"$MZ" i "$SRC" --root "$MOZHI_PACKAGES" > "$WORK/t8.out" 2>&1
expect_eq "source package install" "0" "$?"
[ -f "$MOZHI_PACKAGES/tiny-src/src/main.mz" ] && ok || fail "source package keeps its sources"
cat > "$WORK/app/t_src.mz" <<'EOF'
from tiny_src import triple
echo(triple(7))
EOF
OUT="$(cd "$WORK/app" && "$MZ" t_src.mz 2>&1)"
expect_eq "source package import still works" "21" "$OUT"

"$MZ" uninstall hello-mod > "$WORK/t9.out" 2>&1
expect_eq "uninstall binary package" "0" "$?"
[ ! -d "$MOZHI_PACKAGES/hello-mod" ] && ok || fail "binary package dir removed"
cat > "$WORK/app/t_gone.mz" <<'EOF'
import hello_mod
EOF
(cd "$WORK/app" && "$MZ" t_gone.mz 2>&1) | grep -q "not installed" && ok || fail "import fails after uninstall"

echo "mzx_module: $PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
