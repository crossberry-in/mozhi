#!/bin/sh
# run-integration.sh — automated cross-language integration tests.
#
# Builds every integration layer from source and asserts the observable
# behaviour of each example. Exit code 0 means every layer passed.
#
# Layers exercised:
#   [1] engine unit tests          cargo test -p mozhi-engine
#   [2] engine shared library      cargo build -p mozhi-engine --release
#   [3] MZX fixtures               mz build (released CLI or MZ override)
#   [4] C host API                 compile + run + assert
#   [5] C++ RAII wrapper           compile + run + assert
#   [6] Python ctypes binding      run + assert (+ error path)
#   [7] Rust safe binding          cargo run + assert (+ error path)
#   [8] Node.js koffi binding      run + assert (+ error path)
#   [9] native modules (3.10)      interpreter build + import assertions
#  [10] portable MZX example       build/verify/seal + external host run
#
# Environment overrides:
#   MZ=path-to-mz           Mozhi CLI (default: `mz` on PATH)
#   SKIP_NODE=1             skip the Node.js layer (needs npm+koffi)
#   SKIP_INTERPRETER=1      skip the interpreter layer (needs g++/make)
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
bindings=$(CDPATH= cd -- "$here/.." && pwd)
repo=$(CDPATH= cd -- "$bindings/.." && pwd)
LIBDIR=$repo/target/release
CARGO=${CARGO:-$HOME/.cargo/bin/cargo}
[ -x "$CARGO" ] || CARGO=$(command -v cargo || true)
export MOZHI_ENGINE_LIB=$LIBDIR/libmozhi_engine.so

pass=0; fail=0; skipped=0
record() { # record <status> <label>
    case "$1" in
        PASS) pass=$((pass+1)); printf '  [PASS] %s\n' "$2" ;;
        FAIL) fail=$((fail+1)); printf '  [FAIL] %s\n' "$2" ;;
        SKIP) skipped=$((skipped+1)); printf '  [SKIP] %s\n' "$2" ;;
    esac
}
assert_contains() { # assert_contains <haystack-file-or-string> <needle> <label>
    case "$2" in
        *"$3"*) record PASS "$4" ;;
        *) printf '    expected to contain: %s\n    got: %s\n' "$3" "$2"; record FAIL "$4" ;;
    esac
}

echo "== [0] toolchain preflight =="
if [ -z "${MZ:-}" ] && ! command -v mz >/dev/null 2>&1; then
    echo "mz CLI not found (install: curl -fsSL https://cbmozhi.netlify.app/install.sh | sh)"; exit 2
fi
MZ=${MZ:-mz}
command -v "$MZ" >/dev/null 2>&1 || { echo "MZ=$MZ not executable"; exit 2; }

echo "== [1][2] engine library =="
"$CARGO" test -p mozhi-engine --release --manifest-path "$repo/Cargo.toml" >/tmp/mozhi-integration-engine-test.log 2>&1 \
    && record PASS "engine unit tests (cargo test -p mozhi-engine)" \
    || record FAIL "engine unit tests (cargo test -p mozhi-engine)"
"$CARGO" build -p mozhi-engine --release --manifest-path "$repo/Cargo.toml" >/tmp/mozhi-integration-engine-build.log 2>&1 \
    && record PASS "engine shared library build" \
    || record FAIL "engine shared library build"
[ -f "$LIBDIR/libmozhi_engine.so" ] || { echo "engine library missing — aborting"; exit 2; }
symbols=$(nm -D "$LIBDIR/libmozhi_engine.so" | grep -c ' T mz_runtime_')
[ "$symbols" = 4 ] && record PASS "ABI exports: 4 mz_runtime_* symbols" \
    || record FAIL "ABI exports: found $symbols, expected 4"

echo "== [3] MZX fixtures =="
fix=$here/fixtures
"$MZ" build "$fix/hello.mz" --format mzx --mode portable -o "$fix/hello.mzx" >/dev/null \
    && "$MZ" build "$fix/multiply.mz" --format mzx --mode portable -o "$fix/multiply.mzx" >/dev/null \
    && "$MZ" build "$fix/stats.mz" --format mzx --mode portable -o "$fix/stats.mzx" >/dev/null \
    && record PASS "fixtures built (hello, multiply, stats)" \
    || record FAIL "fixture build"
"$MZ" verify "$fix/hello.mzx" >/dev/null && record PASS "mz verify hello.mzx" \
    || record FAIL "mz verify hello.mzx"
abi_line=$("$MZ" inspect "$fix/hello.mzx" | head -1)
assert_contains "inspect" "$abi_line" "integrity SHA256" "inspect reports SHA256 integrity"
# Negative fixtures: a too-short file and a tampered package (payload byte flipped).
printf 'not a package' > "$fix/garbage.mzx"
python3 - "$fix" <<'PYEOF'
import pathlib, sys
fix = pathlib.Path(sys.argv[1])
data = bytearray((fix / "hello.mzx").read_bytes())
data[100] ^= 0xFF
(fix / "tampered.mzx").write_bytes(bytes(data))
PYEOF

echo "== [4] C host API =="
build=/tmp/mozhi-integration; mkdir -p "$build"
cc -std=c11 -O2 -I "$bindings/include" "$bindings/examples/c-package-runner/c-package-runner.c" \
    -L "$LIBDIR" -Wl,-rpath,"$LIBDIR" -lmozhi_engine -o "$build/c-package-runner" 2>/dev/null \
    && record PASS "C host compiles against mozhi.h" \
    || record FAIL "C host compile"
c_out=$("$build/c-package-runner" "$fix/hello.mzx" 2>&1)
assert_contains c "$c_out" "engine ABI: 1" "C: ABI version check"
assert_contains c "$c_out" "hello from Mozhi" "C: stdout captured through ABI"
assert_contains c "$c_out" "runtime released" "C: deterministic teardown"
bad=$("$build/c-package-runner" "$fix/garbage.mzx" 2>&1 || true)
assert_contains c "$bad" "load failed" "C: invalid package rejected with diagnostic"
tam=$("$build/c-package-runner" "$fix/tampered.mzx" 2>&1 || true)
assert_contains c "$tam" "SHA256 mismatch" "C: tampered package rejected (SHA256 seal)"

echo "== [5] C++ RAII wrapper =="
g++ -std=c++17 -O2 -I "$bindings/include" "$bindings/examples/cpp-app/cpp-app.cpp" \
    -L "$LIBDIR" -Wl,-rpath,"$LIBDIR" -lmozhi_engine -o "$build/cpp-app" 2>/dev/null \
    && record PASS "C++ wrapper compiles (mozhi.hpp)" \
    || record FAIL "C++ wrapper compile"
cpp_out=$("$build/cpp-app" "$fix/multiply.mzx" 2>&1)
assert_contains cpp "$cpp_out" "Mozhi said: 42" "C++: execute_file returns stdout"

echo "== [6] Python ctypes binding =="
py_out=$(python3 "$bindings/examples/python-app/python-app.py" "$fix/multiply.mzx" 2>&1)
assert_contains py "$py_out" "engine ABI: 1" "Python: ABI probe"
assert_contains py "$py_out" "Mozhi said: 42" "Python: run() captures stdout"
py_err=$(python3 "$bindings/examples/python-app/python-app.py" "$fix/tampered.mzx" 2>&1 || true)
assert_contains py "$py_err" "PKG001" "Python: MozhiError carries engine diagnostic"

echo "== [7] Rust safe binding =="
rs_out=$("$CARGO" run --manifest-path "$bindings/examples/rust-app/Cargo.toml" --release --quiet -- "$fix/multiply.mzx" 2>&1)
assert_contains rs "$rs_out" "Mozhi said: 42" "Rust: Runtime::run output"
rs_err=$("$CARGO" run --manifest-path "$bindings/examples/rust-app/Cargo.toml" --release --quiet -- "$fix/tampered.mzx" 2>&1 || true)
assert_contains rs "$rs_err" "PKG001" "Rust: MozhiError carries engine diagnostic"

echo "== [8] Node.js koffi binding =="
if [ "${SKIP_NODE:-0}" = 1 ] || [ ! -d "$bindings/nodejs/node_modules/koffi" ]; then
    record SKIP "Node.js layer (koffi missing or SKIP_NODE=1)"
else
    node_out=$(node "$bindings/examples/nodejs-app/nodejs-app.js" "$fix/multiply.mzx" 2>&1)
    assert_contains node "$node_out" "Mozhi said: 42" "Node.js: run() output"
    node_err=$(node "$bindings/examples/nodejs-app/nodejs-app.js" "$fix/tampered.mzx" 2>&1 || true)
    assert_contains node "$node_err" "PKG001" "Node.js: MozhiError diagnostic"
fi

echo "== [9] native modules (3.10 interpreter) =="
if [ "${SKIP_INTERPRETER:-0}" = 1 ]; then
    record SKIP "interpreter layer (SKIP_INTERPRETER=1)"
else
    if [ ! -x "$repo/interpreter/build/mozhi" ]; then
        make -C "$repo/interpreter" MOZHI_NATIVE=0 >/tmp/mozhi-integration-interp-build.log 2>&1 || true
    fi
    if [ -x "$repo/interpreter/build/mozhi" ]; then
        interp_out=$("$repo/interpreter/build/mozhi" run "$bindings/examples/native-modules/stats.mz" 2>&1)
        assert_contains interp "$interp_out" "1200" "interpreter: import math + json + local module"
        imp_err=$("$MZ" run "$here/fixtures/import_native.mz" 2>&1 || true)
        assert_contains interp "$imp_err" "SRC001" "native CLI rejects imports (SRC001)"
    else
        record SKIP "interpreter build unavailable"
    fi
fi

echo "== [10] portable MZX example =="
if [ -x "$build/c-package-runner" ]; then
    RUNNER="$build/c-package-runner" "$bindings/examples/mzx-portable/verify-and-run.sh" >/tmp/mozhi-integration-f.log 2>&1
    f_out=$(cat /tmp/mozhi-integration-f.log)
    assert_contains f "$f_out" "verified: MZX 1.0 runtime ABI 1" "MZX: verify + ABI agreement"
    assert_contains f "$f_out" "385" "MZX: external host executes verified package"
fi

echo
echo "integration summary: $pass passed, $fail failed, $skipped skipped"
[ "$fail" = 0 ] || exit 1
exit 0
