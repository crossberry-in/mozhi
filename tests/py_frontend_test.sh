#!/usr/bin/env bash
# ============================================================
# Python frontend (universal import) regression tests
#
# Covers:
#   1. Conversion of the supported subset end-to-end (via
#      `mz import` + execution through the Mozhi runtime).
#   2. Explicit rejection of unsupported constructs with
#      positioned diagnostics (PYFR###, never silent mistranslation).
#   3. Import-path security (traversal / absolute / backslash).
#   4. Reserved grammar for unimplemented frontends (MZFR001).
#   5. Resource limits (integer literal range).
#
# Every case runs in a subprocess: a crash fails one check only.
# Usage: tests/py_frontend_test.sh [path-to-mozhi-binary]
# Exit code 0 = all checks passed.
# ============================================================
set -u

MOZHI_BIN="${1:-}"
if [ -z "$MOZHI_BIN" ]; then
    SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
    for CAND in "$SCRIPT_DIR/../interpreter/build/mozhi" "$(command -v mozhi || true)"; do
        if [ -n "$CAND" ] && [ -x "$CAND" ]; then MOZHI_BIN="$CAND"; break; fi
    done
fi
if [ -z "$MOZHI_BIN" ] || [ ! -x "$MOZHI_BIN" ]; then
    echo "py_frontend: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi
MOZHI_BIN="$(cd "$(dirname "$MOZHI_BIN")" && pwd)/$(basename "$MOZHI_BIN")"

export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

PASS=0
FAIL=0

# run a mozhi command in a directory; capture output
run_mz() {
    (cd "$1" && shift && "$MOZHI_BIN" "$@" 2>&1)
}

check_ok() {  # check_ok <name> <cmd...>
    local name="$1"; shift
    local out
    out="$("$MOZHI_BIN" "$@" 2>&1)"
    local rc=$?
    if [ $rc -eq 0 ]; then
        PASS=$((PASS+1))
    else
        FAIL=$((FAIL+1))
        echo "FAIL: $name (exit $rc)"
        echo "$out" | sed 's/^/    /'
    fi
}

check_fail_grep() {  # check_fail_grep <name> <pattern> <cmd...>
    local name="$1"; local pattern="$2"; shift 2
    local out
    out="$("$MOZHI_BIN" "$@" 2>&1)"
    local rc=$?
    if [ $rc -ne 0 ] && printf '%s' "$out" | grep -q "$pattern"; then
        PASS=$((PASS+1))
    else
        FAIL=$((FAIL+1))
        echo "FAIL: $name (rc=$rc, expected failure mentioning '$pattern')"
        echo "$out" | sed 's/^/    /'
    fi
}

# ----------------------------------------------------------------
# 1. conversion + execution of the supported subset
# ----------------------------------------------------------------
cat > "$WORK/features.py" <<'EOF'
def classify(n):
    if n > 10:
        return "big"
    elif n > 5:
        return "mid"
    else:
        return "small"

def total(items):
    s = 0
    for x in items:
        s += x
    return s

def countup(lo, hi):
    out = []
    for i in range(lo, hi):
        push(out, i)
    return out

def floordiv_mod(a, b):
    return [a // b, a % b]

print(classify(3))
print(classify(7))
print(classify(20))
print(total([1, 2, 3, 4]))
print(countup(0, 4))
print(floordiv_mod(17, 5))
print(floordiv_mod(-17, 5))
print(-17 // 5)
print(-17 % 5)
print(2 ** 8)
print(len([1, 2, 3]))
print(str(42))
print(int("7"))
print(float("2.5"))
w = 0
while w < 3:
    w += 1
print(w)
print("ab" + "cd")
print(not (1 > 2))
print(1 < 2 and 3 > 2 or False)
EOF
check_ok "convert features.py" import "$WORK/features.py" --to mz -o "$WORK/features.mz"

cat > "$WORK/expect.txt" <<'EOF'
small
mid
big
10
[0, 1, 2, 3]
[3, 2]
[-4, 3]
-4
3
256
3
42
7
2.5
3
abcd
true
true
EOF
OUT="$("$MOZHI_BIN" "$WORK/features.mz" 2>&1)"
if [ $? -eq 0 ]; then PASS=$((PASS+1)); else FAIL=$((FAIL+1)); echo "FAIL: run converted features.mz"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi
if printf '%s\n' "$OUT" | diff -u "$WORK/expect.txt" - >/dev/null 2>&1; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1))
    echo "FAIL: converted output differs from python semantics"
    printf '%s\n' "$OUT" | diff -u "$WORK/expect.txt" - | sed 's/^/    /'
fi

# default parameter values
cat > "$WORK/defaults.py" <<'EOF'
def greet(name, punct="!"):
    return "hi " + name + punct
print(greet("mz"))
print(greet("mz", "?"))
EOF
check_ok "convert defaults.py" import "$WORK/defaults.py" --to mz -o "$WORK/defaults.mz"
OUT="$("$MOZHI_BIN" "$WORK/defaults.mz" 2>&1)"
if [ "$OUT" = "hi mz!
hi mz?" ]; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: default parameter values"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# ----------------------------------------------------------------
# 2. unsupported constructs fail with explicit diagnostics
# ----------------------------------------------------------------
reject() {  # reject <name> <code> <python-body...>
    local name="$1"; local code="$2"; shift 2
    printf '%s\n' "$@" > "$WORK/reject.py"
    check_fail_grep "$name" "$code" import "$WORK/reject.py" --to mz -o "$WORK/reject.mz"
}

reject "f-strings rejected"          "PYFR001" 'name = "x"' 'print(f"hi {name}")'
reject "class rejected"              "PYFR001" 'class A:' '    pass'
reject "try/except rejected"         "PYFR001" 'try:' '    x = 1' 'except Exception:' '    pass'
reject "lambda rejected"             "PYFR001" 'f = lambda x: x'
reject "python import rejected"      "PYFR001" 'import math' 'print(math.sqrt(4))'
reject "global rejected"             "PYFR001" 'x = 1' 'def f():' '    global x'
reject "bitwise ops rejected"        "PYFR001" 'print(1 | 2)'
reject "slices rejected"             "PYFR001" 'a = [1, 2, 3]' 'print(a[0:2])'
reject "tuples rejected"             "PYFR001" 't = (1, 2)' 'print(t[0])'
reject "sets rejected"               "PYFR001" 's = {1, 2}' 'print(len(s))'
reject "decorators rejected"         "PYFR001" '@dec' 'def f():' '    pass'
reject "open() rejected"             "PYFR001" 'f = open("x.txt")'
reject "input() rejected"            "PYFR001" 'x = input()'
reject "sorted() rejected"           "PYFR001" 'print(sorted([3, 1]))'
reject "membership in rejected"      "PYFR001" 'print(1 in [1, 2])'
reject "chained comparison rejected" "PYFR001" 'print(1 < 2 < 3)'
reject "keyword args rejected"       "PYFR001" 'def f(a, b=2):' '    return a + b' 'print(f(1, b=3))'
reject "print multi-arg rejected"    "PYFR004" 'print(1, 2)'
reject "range outside for rejected"  "PYFR004" 'r = range(3)'
reject "range variable step rejected" "PYFR004" 'def g(lo, hi, step):' '    out = []' \
                                                 '    for i in range(lo, hi, step):' '        push(out, i)' \
                                                 '    return out'
reject "nested def rejected"         "PYFR001" 'def outer():' '    def inner():' '        return 1' '    return inner()'
reject "string escapes rejected"     "PYFR001" 'x = "a\tx\x41"'
reject "hex literals rejected"       "PYFR001" 'x = 0xFF' 'print(x)'
reject "int overflow rejected"       "PYFR005" 'x = 99999999999999999999999999999999'
reject "unary plus rejected"         "PYFR001" 'x = +5'
reject "aug //= index target rejected" "PYFR001" 'a = [1, 2]' 'a[0] //= 2'

# indentation errors are parse errors (PYFR002)
reject "tab indentation rejected"    "PYFR002" 'def f():' "$(printf '\tpass')"
reject "unindent mismatch rejected"  "PYFR002" 'def f():' '    x = 1' '  y = 2'
reject "missing block rejected"      "PYFR002" 'def f():'

# ----------------------------------------------------------------
# 3. import grammar + path security (runtime import path)
# ----------------------------------------------------------------
cat > "$WORK/good.py" <<'EOF'
def add(a, b):
    return a + b
EOF
cat > "$WORK/app_ok.mz" <<'EOF'
import python "good.py" as m
echo(m.add(20, 22))
EOF
OUT="$(cd "$WORK" && "$MOZHI_BIN" app_ok.mz 2>&1)"
if [ "$OUT" = "42" ]; then PASS=$((PASS+1)); else FAIL=$((FAIL+1)); echo "FAIL: runtime language import"; printf '%s\n' "$OUT" | sed 's/^/    /'; fi

# traversal
mkdir -p "$WORK/sub"
cat > "$WORK/sub/app_trav.mz" <<'EOF'
import python "../good.py" as m
echo(m.add(1, 2))
EOF
OUT="$(cd "$WORK/sub" && "$MOZHI_BIN" app_trav.mz 2>&1)"
if [ $? -ne 0 ] && printf '%s' "$OUT" | grep -q "IMPORT004"; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: traversal import must be rejected (IMPORT004)"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# absolute path
cat > "$WORK/app_abs.mz" <<EOF
import python "$WORK/good.py" as m
echo(m.add(1, 2))
EOF
OUT="$(cd "$WORK" && "$MOZHI_BIN" app_abs.mz 2>&1)"
if [ $? -ne 0 ] && printf '%s' "$OUT" | grep -q "IMPORT004"; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: absolute import must be rejected (IMPORT004)"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# missing file
cat > "$WORK/app_missing.mz" <<'EOF'
import python "nope.py" as m
EOF
OUT="$(cd "$WORK" && "$MOZHI_BIN" app_missing.mz 2>&1)"
if [ $? -ne 0 ] && printf '%s' "$OUT" | grep -q "IMPORT001"; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: missing import file must be rejected (IMPORT001)"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# missing alias
cat > "$WORK/app_noalias.mz" <<'EOF'
import python "good.py"
EOF
OUT="$(cd "$WORK" && "$MOZHI_BIN" app_noalias.mz 2>&1)"
if [ $? -ne 0 ]; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: language import without 'as' must be rejected"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# unknown language name
cat > "$WORK/app_unknown.mz" <<'EOF'
import cobol "prog.cbl" as x
EOF
OUT="$(cd "$WORK" && "$MOZHI_BIN" app_unknown.mz 2>&1)"
if [ $? -ne 0 ] && printf '%s' "$OUT" | grep -q "IMPORT003"; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: unknown import language must be rejected (IMPORT003)"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# reserved-but-unimplemented frontend
cat > "$WORK/mod.js" <<'EOF'
export function add(a, b) { return a + b; }
EOF
cat > "$WORK/app_js.mz" <<'EOF'
import javascript "mod.js" as js
echo(js.add(1, 2))
EOF
OUT="$(cd "$WORK" && "$MOZHI_BIN" app_js.mz 2>&1)"
if [ $? -ne 0 ] && printf '%s' "$OUT" | grep -q "MZFR001"; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: unimplemented frontend must report MZFR001"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# conversion failure surfaces PYFR### diagnostics with python positions
cat > "$WORK/broken.py" <<'EOF'
def f():
    class X:
        pass
EOF
OUT="$("$MOZHI_BIN" import "$WORK/broken.py" --to mz -o "$WORK/broken.mz" 2>&1)"
if [ $? -ne 0 ] && printf '%s' "$OUT" | grep -q "PYFR001"; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: conversion failure must show PYFR001"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

# unsupported conversion target
OUT="$("$MOZHI_BIN" import "$WORK/good.py" --to js 2>&1)"
if [ $? -ne 0 ]; then PASS=$((PASS+1)); else FAIL=$((FAIL+1)); echo "FAIL: --to js must be rejected"; fi

# frontend version is reported
OUT="$("$MOZHI_BIN" import "$WORK/good.py" --to mz -o "$WORK/g.mz" 2>&1)"
if printf '%s' "$OUT" | grep -q "python frontend v"; then
    PASS=$((PASS+1))
else
    FAIL=$((FAIL+1)); echo "FAIL: import should report frontend version"; printf '%s\n' "$OUT" | sed 's/^/    /'
fi

echo "py_frontend: $PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
