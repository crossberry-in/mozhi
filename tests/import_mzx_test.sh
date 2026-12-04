#!/usr/bin/env bash
# ============================================================
# Universal-import integration tests (First Implementation Milestone)
#
# Covers:
#   1. Interpreter-side milestone: python module imported into a
#      Mozhi program and executed (math.add(20,22) == 42).
#   2. `mz import` conversion to reviewable .mz + execution.
#   3. (Conditional) packaging through the experimental native
#      compiler CLI (compiler/main, `mz build --format mzx --mode
#      portable`, `mz inspect`, `mz verify`, `mz run`) when that
#      binary has been built locally. Skipped with a clear note
#      when it is absent — never claimed to run without it.
#
# Usage: tests/import_mzx_test.sh [path-to-mozhi-binary] [path-to-native-mz]
# Exit code 0 = all checks passed (or skipped sections skipped cleanly).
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
    echo "import_mzx: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi
MOZHI_BIN="$(cd "$(dirname "$MOZHI_BIN")" && pwd)/$(basename "$MOZHI_BIN")"

NATIVE_MZ="${2:-${MOZHI_312_BIN:-}}"
if [ -z "$NATIVE_MZ" ]; then
    for CAND in "$SCRIPT_DIR/../target/release/mz" "$(command -v mz || true)"; do
        if [ -n "$CAND" ] && [ -x "$CAND" ] && "$CAND" version 2>/dev/null | grep -q "experimental native"; then
            NATIVE_MZ="$CAND"; break
        fi
    done
fi

export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
PASS=0
FAIL=0
ok()   { PASS=$((PASS+1)); }
fail() { FAIL=$((FAIL+1)); echo "FAIL: $*"; }

# ----------------------------------------------------------------
# 1. interpreter-side milestone
# ----------------------------------------------------------------
mkdir -p "$WORK/app/modules"
cat > "$WORK/app/modules/math.py" <<'PYEOF'
def add(a, b):
    return a + b

def square(x):
    return x * x

def fib(n):
    if n < 2:
        return n
    a = 0
    b = 1
    for i in range(2, n + 1):
        t = a + b
        a = b
        b = t
    return b
PYEOF
cat > "$WORK/app/app.mz" <<'MZEOF'
import python "modules/math.py" as math

echo(math.add(20, 22))
echo(math.square(7))
echo(math.fib(10))
MZEOF
OUT="$(cd "$WORK/app" && "$MOZHI_BIN" app.mz 2>&1)"
if [ "$OUT" = "42
49
55" ]; then ok; else fail "import python + run"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi

# conversion -> reviewable .mz -> run (standalone milestone python)
cat > "$WORK/app/app.py" <<'PYEOF'
def add(a, b):
    return a + b

def main():
    print(add(20, 22))

main()
PYEOF
OUT="$(cd "$WORK/app" && "$MOZHI_BIN" import app.py --to mz -o app_py.mz 2>/dev/null && "$MOZHI_BIN" app_py.mz 2>&1)"
if [ "$OUT" = "42" ]; then ok; else fail "mz import + run converted"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi

# no-python proof on the interpreter path: empty environment run
OUT="$(cd "$WORK/app" && env -i PATH=/nonexistent ASAN_OPTIONS="$ASAN_OPTIONS" "$MOZHI_BIN" app.mz 2>&1)"
if [ "$OUT" = "42
49
55" ]; then ok; else fail "import runs without python on PATH"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi

# ----------------------------------------------------------------
# 2. conditional: packaging via the experimental native compiler CLI
#    (existing MZX 2.0 toolchain, compiler/main). Never faked.
# ----------------------------------------------------------------
if [ -n "$NATIVE_MZ" ] && [ -x "$NATIVE_MZ" ]; then
    OUT="$(cd "$WORK/app" && "$NATIVE_MZ" build app_py.mz --format mzx --mode portable -o app.mzx 2>&1)"
    if [ $? -eq 0 ]; then ok; else fail "native: build mzx"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi
    OUT="$(cd "$WORK/app" && "$NATIVE_MZ" verify app.mzx 2>&1)"
    if [ $? -eq 0 ]; then ok; else fail "native: verify"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi
    OUT="$(cd "$WORK/app" && "$NATIVE_MZ" inspect app.mzx 2>&1)"
    if [ $? -eq 0 ]; then ok; else fail "native: inspect"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi
    OUT="$(cd "$WORK/app" && env -i PATH=/nonexistent "$NATIVE_MZ" run app.mzx 2>&1)"
    if printf '%s' "$OUT" | grep -q "42"; then ok; else fail "native: portable run"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi
else
    echo "import_mzx: note — experimental native compiler binary not found; MZX packaging checks skipped (documented integration point, not faked)"
fi

echo "import_mzx: $PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
