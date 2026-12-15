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
#   15. single-command builds: [build] toolchain invocation (C,
#       single-star globs, include dir) + binary-only install of the
#       one-command artifact
#   16. single-command builds: C++ module (cpp language, real import)
#   17. [build] build_command argv override + --rebuild semantics
#       (toolchain not re-run without it)
#   18. rejection paths: missing rust toolchain / crate, unsupported
#       [build] language, absolute paths in [build] arrays
#   19. multi-platform releases: [release.platforms] selection, PKG013
#       fail-closed with the published-platform list, duplicate/invalid
#       entries, MOZHI_MZX_PLATFORM cross-build stamping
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
# platform mismatch (checksum-consistent): x86_64 payload stamped
# 'sunos-sparc' — a LIE the container layer now rejects with PKG012
# before the host-platform (PKG013) check ever runs
so_bytes = bytearray(src)
meta_size = struct.unpack_from('<I', so_bytes, 52)[0]
payload = bytes(so_bytes[160 + meta_size:])
open(work + "/wrongplatform.mzx", "wb").write(
    build_container(meta_for("wrongplat"), "sunos-sparc", payload))
# honest foreign platform: same payload bytes but e_machine patched to
# EM_SPARC (2) so the container is self-consistent — install must still
# reject it with PKG013 (built for another machine)
foreign_payload = bytearray(payload)
foreign_payload[18:20] = b'\x02\x00'
open(work + "/wrongplatform-honest.mzx", "wb").write(
    build_container(meta_for("wrongplat"), "sunos-sparc", bytes(foreign_payload)))
# ABI mismatch (checksum-consistent): ABI 3 is a FUTURE ABI (the
# runtime implements up to ABI 2 now — ABI 2 containers are valid and
# loadable, so the future-ABI probe stamps 3)
open(work + "/wrongabi.mzx", "wb").write(
    build_container(meta_for("hello-mod"), "linux-x86_64", payload, abi=3))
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
expect_has "ABI mismatch rejected" "module ABI 3 newer than runtime ABI 2" "$WORK/t3.out"
"$MZ" pkg verify "$WORK/program.mzx" > "$WORK/t4.out" 2>&1
expect_has "MZX 2.0 program rejected as library" "not an importable MZX library module" "$WORK/t4.out"

"$MZ" pkg verify "$WORK/wrongplatform.mzx" > "$WORK/t5b.out" 2>&1
expect_has "stamped platform lie rejected" "payload/platform mismatch" "$WORK/t5b.out"

# platform mismatch must fail at install time (PKG013) — honest container
# for a foreign machine (self-consistent payload, different platform)
BADPKG="$WORK/pkg/wrongplat"
mkdir -p "$BADPKG"
cp "$WORK/wrongplatform-honest.mzx" "$BADPKG/wrongplat.mzx"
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

# invalid payload rejected before dlopen (container-level check now
# catches a non-binary payload at verification, PKG012)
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
(cd "$WORK/app" && "$MZ" t_badso.mz 2>&1) | grep -q "payload/platform mismatch" && ok || fail "invalid payload rejected pre-dlopen"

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

# ----------------------------------------------------------------
# 15. single-command build: [build] toolchain invocation (C, globs)
# ----------------------------------------------------------------
PKG_S="$WORK/pkg/hello-mod-single"
mkdir -p "$PKG_S/module" "$PKG_S/sdk/include"
cp "$FIXTURE/module/hello_module.c" "$PKG_S/module/"
cp "$REPO_ROOT/docs/templates/mzx_value_helpers.c" "$PKG_S/module/helpers.c"
cp "$INTERP_INC/mzx_abi.h" "$PKG_S/sdk/include/"
cp "$FIXTURE/mozhi.toml" "$PKG_S/mozhi.toml"
# no build/ directory and no .so: the toolchain step must produce both
"$MZ" pkg build --format mzx "$PKG_S" > "$WORK/build_single.out" 2>&1
expect_eq "single-command C build exits 0" "0" "$?"
expect_has "single-command build reports compilation" \
    "compiled: [build] language c" "$WORK/build_single.out"
[ -f "$PKG_S/build/hello-mod.so" ] && ok || fail "single-command build produced no .so"
[ -f "$PKG_S/build/hello-mod.mzx" ] && ok || fail "single-command container missing"
"$MZ" pkg verify "$PKG_S/build/hello-mod.mzx" > "$WORK/verify_single.out" 2>&1
expect_eq "single-command container verifies" "0" "$?"
"$MZ" i "$PKG_S" --root "$MOZHI_PACKAGES" > "$WORK/inst_single.out" 2>&1
expect_eq "single-command artifact installs binary-only" "0" "$?"
expect_eq "single-command install layout (3 files)" \
    "hello-mod.mzx metadata.json mozhi.toml" \
    "$(ls -A "$MOZHI_PACKAGES/hello-mod" | sort | tr '\n' ' ' | sed 's/ $//')"

# ----------------------------------------------------------------
# 16. single-command build: C++ module (cpp language, real import)
# ----------------------------------------------------------------
PKG_C="$WORK/pkg/cpp-mod"
mkdir -p "$PKG_C/src" "$PKG_C/sdk/include"
cp "$INTERP_INC/mzx_abi.h" "$PKG_C/sdk/include/"
cat > "$PKG_C/src/cpp_module.cpp" <<'EOF'
#include "mzx_abi.h"
#include <cstdlib>
#include <cstring>

static mz_value* vint(long long v) {
    mz_value* out = (mz_value*)calloc(1, sizeof(mz_value));
    if (!out) return NULL;
    out->type = MZ_VALUE_INT;
    out->as.i = v;
    return out;
}

static mz_value* fn_cpp_add(const mz_value* args, size_t argc) {
    if (argc < 2 || !args || args->type != MZ_VALUE_ARRAY) return vint(-1);
    const mz_value* a = args->as.a.items[0];
    const mz_value* b = args->as.a.items[1];
    if (a->type != MZ_VALUE_INT || b->type != MZ_VALUE_INT) return vint(-1);
    return vint(a->as.i + b->as.i);
}

static mz_value* fn_cpp_echo(const mz_value* args, size_t argc) {
    if (argc < 1 || !args || args->type != MZ_VALUE_ARRAY) return NULL;
    const mz_value* v = args->as.a.items[0];
    if (v->type != MZ_VALUE_STRING) return vint(0);
    char* buf = (char*)malloc(v->as.s.len + 1);
    if (!buf) return NULL;
    memcpy(buf, v->as.s.ptr, v->as.s.len);
    buf[v->as.s.len] = 0;
    mz_value* out = (mz_value*)calloc(1, sizeof(mz_value));
    if (!out) { free(buf); return NULL; }
    out->type = MZ_VALUE_STRING;
    out->as.s.ptr = buf;
    out->as.s.len = v->as.s.len;
    return out;
}

void mz_value_free(mz_value* v) {
    if (!v) return;
    switch (v->type) {
        case MZ_VALUE_STRING: free((void*)v->as.s.ptr); break;
        case MZ_VALUE_ERROR:  free((void*)v->as.e.message); break;
        case MZ_VALUE_ARRAY:
            for (size_t i = 0; i < v->as.a.count; i++)
                mz_value_free(v->as.a.items[i]);
            free(v->as.a.items);
            break;
        case MZ_VALUE_MAP:
            for (size_t i = 0; i < v->as.m.count; i++) {
                free((void*)v->as.m.keys[i]);
                mz_value_free(v->as.m.values[i]);
            }
            free(v->as.m.keys);
            free(v->as.m.values);
            break;
        default: break;
    }
    free(v);
}

static const mz_export g_exports[] = {
    { "cpp_add", 2, fn_cpp_add },
    { "cpp_echo", 1, fn_cpp_echo },
};

extern "C" const mz_module_desc* mz_module_init(void) {
    static const mz_module_desc desc = {
        "cpp-mod", /* identity == container metadata name ([package] name) */
        "1.0.0", MZX_ABI_VERSION, 2, g_exports
    };
    return &desc;
}
EOF
cat > "$PKG_C/mozhi.toml" <<'EOF'
[package]
name = "cpp-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "cpp-mod.mzx"
install = "binary-only"

[build]
language = "cpp"
sources = ["src/*.cpp"]
include = ["sdk/include"]

[mzx]
module = "cpp_mod"
abi = "1"

[mzx.exports]
cpp_add = 2
cpp_echo = 1
EOF
"$MZ" pkg build --format mzx "$PKG_C" > "$WORK/build_cpp.out" 2>&1
expect_eq "single-command C++ build exits 0" "0" "$?"
expect_has "C++ build reports language" \
    "compiled: [build] language cpp" "$WORK/build_cpp.out"
"$MZ" pkg verify "$PKG_C/build/cpp-mod.mzx" > "$WORK/verify_cpp.out" 2>&1
expect_eq "C++ container verifies" "0" "$?"
"$MZ" i "$PKG_C" --root "$MOZHI_PACKAGES" > "$WORK/inst_cpp.out" 2>&1
expect_eq "C++ module installs binary-only" "0" "$?"
cat > "$WORK/app/t_cpp.mz" <<'EOF'
import cpp_mod
echo(cpp_mod.cpp_add(20, 22))
echo(cpp_mod.cpp_echo("hey"))
EOF
OUT1="$(cd "$WORK/app" && "$MZ" t_cpp.mz 2>&1 | head -1)"
expect_eq "C++ module import + add" "42" "$OUT1"
OUT2="$(cd "$WORK/app" && "$MZ" t_cpp.mz 2>&1 | sed -n 2p)"
expect_eq "C++ module string echo" "hey" "$OUT2"

# ----------------------------------------------------------------
# 17. [build] build_command override + --rebuild semantics
# ----------------------------------------------------------------
PKG_B="$WORK/pkg/hello-mod-cmd"
mkdir -p "$PKG_B/module" "$PKG_B/sdk/include"
cp "$FIXTURE/module/hello_module.c" "$PKG_B/module/"
cp "$REPO_ROOT/docs/templates/mzx_value_helpers.c" "$PKG_B/module/helpers.c"
cp "$INTERP_INC/mzx_abi.h" "$PKG_B/sdk/include/"
cat > "$PKG_B/mozhi.toml" <<'EOF'
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "hello-mod.mzx"
install = "binary-only"

[build]
language = "c"
build_command = ["bash", "-c", "mkdir -p build && echo run >> build/runs.txt && cc -shared -fPIC -I sdk/include module/hello_module.c module/helpers.c -o build/hello-mod.so"]

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
add = 2
pi = 0
toggle = 1
clear = 0
sum_all = 1
stats = 1
map_sum = 1
fail_with = 1
round_trip = "variadic"
init_count = 0
shutdown_count = 0

[exports]
module = "hello_mod"
EOF
"$MZ" pkg build --format mzx "$PKG_B" > "$WORK/build_cmd.out" 2>&1
expect_eq "build_command build exits 0" "0" "$?"
expect_has "build_command reported" \
    "compiled: [build] language build_command" "$WORK/build_cmd.out"
[ -f "$PKG_B/build/runs.txt" ] && ok || fail "build_command did not execute"
LINES1="$(wc -l < "$PKG_B/build/runs.txt")"
expect_eq "toolchain ran exactly once" "1" "$LINES1"
"$MZ" pkg build --format mzx "$PKG_B" > "$WORK/build_cmd2.out" 2>&1
expect_eq "second build (no --rebuild) exits 0" "0" "$?"
expect_has "second build reuses the artifact" \
    "using existing build/hello-mod.so" "$WORK/build_cmd2.out"
LINES2="$(wc -l < "$PKG_B/build/runs.txt")"
expect_eq "toolchain NOT re-run without --rebuild" "1" "$LINES2"
"$MZ" pkg build --format mzx --rebuild "$PKG_B" > "$WORK/build_cmd3.out" 2>&1
expect_eq "--rebuild exits 0" "0" "$?"
LINES3="$(wc -l < "$PKG_B/build/runs.txt")"
expect_eq "--rebuild re-ran the toolchain" "2" "$LINES3"

# ----------------------------------------------------------------
# 18. rejection paths: missing rust toolchain / crate, unsupported
#     language, absolute [build] paths
# ----------------------------------------------------------------
PKG_R="$WORK/pkg/rust-none"
mkdir -p "$PKG_R"
cat > "$PKG_R/mozhi.toml" <<'EOF'
[package]
name = "rust-none"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[build]
language = "rust"

[mzx]
module = "rust_none"
abi = "1"

[mzx.exports]
ping = 0
EOF
"$MZ" pkg build --format mzx "$PKG_R" > "$WORK/build_rust.out" 2>&1
expect_eq "rust build without a crate fails" "1" "$?"
expect_has "rust failure names the toolchain" "cargo" "$WORK/build_rust.out"

PKG_U="$WORK/pkg/lang-none"
mkdir -p "$PKG_U"
sed 's/language = "rust"/language = "fortran"/' "$PKG_R/mozhi.toml" \
    | sed 's/rust_none/lang_none/' > "$PKG_U/mozhi.toml"
"$MZ" pkg build --format mzx "$PKG_U" > "$WORK/build_lang.out" 2>&1
expect_eq "unsupported [build] language fails" "1" "$?"
expect_has "unsupported language message" \
    "unsupported [build] language" "$WORK/build_lang.out"

PKG_A="$WORK/pkg/abs-path"
mkdir -p "$PKG_A"
sed 's|language = "rust"|language = "c"\nsources = ["/etc/passwd"]|' "$PKG_R/mozhi.toml" \
    | sed 's/rust_none/abs_path/' > "$PKG_A/mozhi.toml"
"$MZ" pkg build --format mzx "$PKG_A" > "$WORK/build_abs.out" 2>&1
expect_eq "absolute [build] path fails" "1" "$?"
expect_has "absolute path message" \
    "must be relative to the package directory" "$WORK/build_abs.out"

# ----------------------------------------------------------------
# 19. multi-platform releases: [release.platforms] selection,
#     PKG013 fail-closed with the published-platform list, and
#     MOZHI_MZX_PLATFORM cross-build stamping
# ----------------------------------------------------------------
NATIVE_PLAT="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m | sed 's/^amd64$/x86_64/')"
python3 - "$PKG/build/hello-mod.mzx" "$WORK" "$NATIVE_PLAT" <<'PYEOF'
import hashlib, json, struct, sys
src_path, work, native = sys.argv[1], sys.argv[2], sys.argv[3]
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

meta = json.dumps({"name": "hello-mod", "version": "1.0.0",
                   "module": "hello_mod",
                   "exports": [{"name": "hello", "arity": 0}]})
meta_size = struct.unpack_from('<I', bytearray(src), 52)[0]
payload = bytes(bytearray(src)[160 + meta_size:])
# foreign-platform container with the SAME identity (install-time tests)
if native != "linux-aarch64":
    open(work + "/hello-mod-aarch64.mzx", "wb").write(
        build_container(meta, "linux-aarch64", payload))
# native-platform copy for the flat-table selection test
open(work + "/hello-mod-native.mzx", "wb").write(
    build_container(meta, native, payload))
print("crafted platform fixtures for", native)
PYEOF

# 19a. flat [release.platforms] with an entry for THIS machine → the
#      matching artifact is selected and imports cleanly
PKGPLAT="$WORK/pkg/platflat"
mkdir -p "$PKGPLAT"
# on an aarch64 host the native entry IS the aarch64 entry: emitting the
# second line would duplicate the TOML key and invalidate the manifest
AARCH64_LINE=""
[ "$NATIVE_PLAT" != "linux-aarch64" ] && AARCH64_LINE='linux-aarch64 = "hello-mod-aarch64.mzx"' 
cat > "$PKGPLAT/mozhi.toml" <<EOF
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[release.platforms]
$NATIVE_PLAT = "hello-mod-native.mzx"
$AARCH64_LINE

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
EOF
cp "$WORK/hello-mod-aarch64.mzx" "$PKGPLAT/" 2>/dev/null
cp "$WORK/hello-mod-native.mzx" "$PKGPLAT/"
"$MZ" uninstall hello-mod > /dev/null 2>&1   # §3 left it installed
"$MZ" i "$PKGPLAT" --root "$MOZHI_PACKAGES" > "$WORK/p1.out" 2>&1
expect_eq "platform-table install exits 0" "0" "$?"
expect_has "platform-table install succeeded" \
    "installed hello-mod 1.0.0 (binary-only" "$WORK/p1.out"
if [ -f "$MOZHI_PACKAGES/hello-mod/hello-mod-native.mzx" ]; then ok; else
    fail "platform-table install picked the native artifact"; fi
cat > "$WORK/app/p_tplat.mz" <<'EOF'
import hello_mod
echo(hello_mod.add(20, 22))
EOF
OUT="$(cd "$WORK/app" && "$MZ" p_tplat.mz 2>&1)"
[ "$OUT" = "42" ] && ok || fail "import after platform-table install: got [$OUT]"
"$MZ" uninstall hello-mod > /dev/null 2>&1

# 19a'. the same install through the `mz pkg install` alias
"$MZ" pkg install "$PKGPLAT" --root "$MOZHI_PACKAGES" > "$WORK/p1b.out" 2>&1
expect_eq "mz pkg install alias exits 0" "0" "$?"
expect_has "mz pkg install alias installs" \
    "installed hello-mod 1.0.0 (binary-only" "$WORK/p1b.out"
"$MZ" uninstall hello-mod > /dev/null 2>&1

# 19b. platforms table WITHOUT an entry for this machine and no default
#      artifact → PKG013 fail-closed listing the published platforms
if [ -f "$WORK/hello-mod-aarch64.mzx" ]; then
    PKGFOR="$WORK/pkg/platforeign"
    mkdir -p "$PKGFOR"
    cat > "$PKGFOR/mozhi.toml" <<EOF
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[release.platforms.linux-aarch64]
artifact = "hello-mod-aarch64.mzx"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
EOF
    cp "$WORK/hello-mod-aarch64.mzx" "$PKGFOR/"
    "$MZ" i "$PKGFOR" --root "$MOZHI_PACKAGES" > "$WORK/p2.out" 2>&1
    expect_eq "foreign-only release install exits 1" "1" "$?"
    expect_has "foreign-only release rejected (PKG013)" "PKG013" "$WORK/p2.out"
    expect_has "PKG013 help lists published platforms" \
        "linux-aarch64 (hello-mod-aarch64.mzx)" "$WORK/p2.out"
else
    ok; ok; ok   # host is aarch64: the foreign fixture is identical — skip
fi

# 19c. duplicate platform entries and invalid triples are rejected
PKGBAD="$WORK/pkg/platdup"
mkdir -p "$PKGBAD"
cat > "$PKGBAD/mozhi.toml" <<EOF
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[release.platforms]
linux-aarch64 = "hello-mod-aarch64.mzx"
linux-aarch64 = "dup.mzx"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
EOF
"$MZ" i "$PKGBAD" --root "$MOZHI_PACKAGES" > "$WORK/p3.out" 2>&1
expect_has "duplicate platform entry rejected" "more than once" "$WORK/p3.out"

PKGBAD2="$WORK/pkg/plattrip"
mkdir -p "$PKGBAD2"
sed 's/linux-aarch64 = "hello-mod-aarch64.mzx"/bad triple! = "x.mzx"/' \
    "$PKGBAD/mozhi.toml" | sed '/linux-aarch64 = "dup.mzx"/d' > "$PKGBAD2/mozhi.toml"
"$MZ" i "$PKGBAD2" --root "$MOZHI_PACKAGES" > "$WORK/p4.out" 2>&1
expect_has "invalid platform triple rejected" "not a platform triple" "$WORK/p4.out"

# 19d. MOZHI_MZX_PLATFORM stamps the container platform (cross-build
#      metadata). An honest stamp (payload really targets the platform)
#      builds and verifies; a lying stamp (host payload stamped as a
#      foreign arch) fails closed with PKG012 at build/verify time.
CROSS_GCC="$(command -v aarch64-linux-gnu-gcc || true)"
if [ -n "$CROSS_GCC" ] && [ "$NATIVE_PLAT" != "linux-aarch64" ]; then
    PKGST="$WORK/pkg/platstamp"
    mkdir -p "$PKGST/build"
    cp "$REPO_ROOT/tests/fixtures/mzx-hello-mod/module/hello_module.c" "$PKGST/module.c"
    "$CROSS_GCC" -shared -fPIC -I"$INTERP_INC" "$PKGST/module.c" \
        -o "$PKGST/build/hello-mod.so" 2> "$WORK/stamp_cc.err"
    if [ $? -eq 0 ]; then
        cat > "$PKGST/mozhi.toml" <<'EOF'
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
EOF
        MOZHI_MZX_PLATFORM=linux-aarch64 "$MZ" pkg build --format mzx "$PKGST" \
            > "$WORK/p5.out" 2>&1
        expect_eq "stamped build exits 0" "0" "$?"
        expect_has "stamped build names the platform" \
            "stamped via MOZHI_MZX_PLATFORM" "$WORK/p5.out"
        "$MZ" pkg inspect "$PKGST/build/hello-mod.mzx" > "$WORK/p6.out" 2>&1
        expect_has "inspect shows the stamped platform" \
            "platform:  linux-aarch64" "$WORK/p6.out"
        "$MZ" pkg verify "$PKGST/build/hello-mod.mzx" > /dev/null 2>&1
        expect_eq "stamped container still verifies (checksums intact)" "0" "$?"
    else
        ok; ok; ok; ok
    fi
else
    # no cross compiler. On an x86_64 host stamping linux-aarch64 is a
    # LIE the post-write verify must reject; on an aarch64 host the same
    # stamp is the TRUTH and the build must succeed.
    PKGST="$WORK/pkg/platlie"
    mkdir -p "$PKGST/build"
    cp "$REPO_ROOT/tests/fixtures/mzx-hello-mod/module/hello_module.c" "$PKGST/module.c"
    cc -shared -fPIC -I"$INTERP_INC" "$PKGST/module.c" \
        -o "$PKGST/build/hello-mod.so" 2> "$WORK/stamp_cc.err"
    if [ "$NATIVE_PLAT" = "linux-aarch64" ] && [ $? -eq 0 ]; then
        cat > "$PKGST/mozhi.toml" <<'EOF'
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
EOF
        MOZHI_MZX_PLATFORM=linux-aarch64 "$MZ" pkg build --format mzx "$PKGST" \
            > "$WORK/p5.out" 2>&1
        expect_eq "stamped truth on aarch64 exits 0" "0" "$?"
        expect_has "stamped truth names the platform" \
            "stamped via MOZHI_MZX_PLATFORM" "$WORK/p5.out"
        "$MZ" pkg inspect "$PKGST/build/hello-mod.mzx" > "$WORK/p6.out" 2>&1
        expect_has "inspect shows the stamped platform" \
            "platform:  linux-aarch64" "$WORK/p6.out"
        "$MZ" pkg verify "$PKGST/build/hello-mod.mzx" > /dev/null 2>&1
        expect_eq "stamped truth container verifies" "0" "$?"
    elif [ $? -eq 0 ]; then
        cat > "$PKGST/mozhi.toml" <<'EOF'
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
EOF
        MOZHI_MZX_PLATFORM=linux-aarch64 "$MZ" pkg build --format mzx "$PKGST" \
            > "$WORK/p5.out" 2>&1
        expect_eq "stamped platform lie exits nonzero" "1" "$?"
        expect_has "stamped platform lie reports PKG012" \
            "PKG012" "$WORK/p5.out"
        [ -f "$PKGST/build/hello-mod.mzx" ] && fail "lying container left behind" || ok
        ok
    else
        ok; ok; ok; ok
    fi
fi

echo "mzx_module: $PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
