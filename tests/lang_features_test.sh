#!/usr/bin/env bash
# ============================================================
# Mozhi language-feature regression tests (v3.5)
#
# Covers the runtime-stability release:
#   1. Function arity validation (RUNTIME010) — too few / too
#      many arguments produce a controlled error, never an
#      out-of-bounds read or a crash (nested + recursive calls).
#   2. Default parameter values — evaluation model, earlier
#      parameter references, explicit null vs omitted.
#   3. Variadic ("...rest") parameters — collection, zero-arg
#      case, syntax restrictions.
#   4. String method aliases (to_lower/to_uppercase/length...).
#   5. Safe navigation "?." and null coalescing "??" — lazy
#      right-hand side, false/0/"" are not null.
#   6. map.has type errors on non-map receivers.
#
# Every Mozhi program runs in a subprocess: a native crash in
# one case cannot terminate the suite (it fails that check only).
#
# Usage: tests/lang_features_test.sh [path-to-mozhi-binary]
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
    echo "lang_features: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi
MOZHI_BIN="$(cd "$(dirname "$MOZHI_BIN")" && pwd)/$(basename "$MOZHI_BIN")"

export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}

PASS=0
FAIL=0

check() { # check <name> <expected> <actual>
    if [ "$2" = "$3" ]; then
        PASS=$((PASS + 1))
    else
        FAIL=$((FAIL + 1))
        echo "FAIL: $1 (expected [$2], got [$3])"
    fi
}

# run <file.mz> -> stdout only, exit status in RC (subprocess isolation)
run() {
    OUT="$(timeout 20 "$MOZHI_BIN" "$1" 2>"$1.err")"
    RC=$?
}

# run_expect_err <name> <file.mz> <expected-code>
run_expect_err() {
    run "$2"
    if [ $RC -eq 0 ]; then
        FAIL=$((FAIL + 1)); echo "FAIL: $1 (expected error, got exit 0)"
        return
    fi
    if grep -q "error\[$3\]" "$2.err"; then
        PASS=$((PASS + 1))
    else
        FAIL=$((FAIL + 1)); echo "FAIL: $1 (expected $3 in stderr)"; sed -n '1,4p' "$2.err"
    fi
}

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
cd "$WORK"

# ============================================================
# Section 1 — arity (RUNTIME010)
# ============================================================
cat > arity_few.mz <<'EOF'
fn add(a, b, c) {
    return a + b + c
}
print(add(1, 2))
EOF
run_expect_err "arity: too few arguments is RUNTIME010" arity_few.mz RUNTIME010
run arity_few.mz
check "arity: message names the function" "1" "$(grep -c "function 'add' expects 3 arguments, got 2" arity_few.mz.err)"
check "arity: error carries source location" "1" "$(grep -c 'arity_few.mz:4' arity_few.mz.err)"

cat > arity_many.mz <<'EOF'
fn f(a, b) { return a + b }
print(f(1, 2, 3, 4))
EOF
run_expect_err "arity: too many arguments is RUNTIME010" arity_many.mz RUNTIME010
run arity_many.mz
check "arity: excess message wording" "1" "$(grep -c "expects at most 2 arguments, got 4" arity_many.mz.err)"

cat > arity_nested.mz <<'EOF'
fn inner(a) { return a }
fn outer(a, b, c) { return inner(a) + inner(b) + inner(c) }
print(outer(1, 2))
EOF
run_expect_err "arity: nested calls validated" arity_nested.mz RUNTIME010

cat > arity_recur.mz <<'EOF'
fn fact(n) { if n <= 1 { return 1 } return n * fact(n - 1) }
print(fact(10))
fn bad(n) { return bad(n) }
bad(3)
EOF
run arity_recur.mz
check "arity: valid recursion still works" "3628800" "$OUT"

cat > arity_zero.mz <<'EOF'
fn z() { return 42 }
print(z())
z(1)
EOF
run_expect_err "arity: zero-arg fn rejects excess" arity_zero.mz RUNTIME010

cat > arity_anon.mz <<'EOF'
let f = fn(a, b) { return a + b }
print(f(1))
EOF
run_expect_err "arity: anonymous functions validated" arity_anon.mz RUNTIME010

# ============================================================
# Section 2 — default parameters
# ============================================================
cat > def_greet.mz <<'EOF'
fn greet(name, greeting = "Hello") {
    return greeting + " " + name
}
print(greet("Mozhi"))
print(greet("Mozhi", "Welcome"))
EOF
run def_greet.mz
check "defaults: spec example line 1" "Hello Mozhi" "$(echo "$OUT" | sed -n 1p)"
check "defaults: spec example line 2" "Welcome Mozhi" "$(echo "$OUT" | sed -n 2p)"

cat > def_example.mz <<'EOF'
fn example(a, b = 10) {
    return a + b
}
print(example(5))
print(example(5, 20))
EOF
run def_example.mz
check "defaults: regression example" "15
25" "$OUT"

cat > def_earlier.mz <<'EOF'
fn f(a, b = a * 2) { return a + b }
print(f(5))
print(f(5, 1))
EOF
run def_earlier.mz
check "defaults: may reference earlier parameters" "15
6" "$OUT"

cat > def_explicit_null.mz <<'EOF'
fn g(name, greeting = "Hello") {
    if greeting == null { return "null was explicit" }
    return greeting + " " + name
}
print(g("M"))
print(g("M", null))
EOF
run def_explicit_null.mz
check "defaults: omitted != explicit null" "Hello M
null was explicit" "$OUT"

cat > def_missing.mz <<'EOF'
fn f(a, b) { return a + b }
print(f(1))
EOF
run_expect_err "defaults: missing required still RUNTIME010" def_missing.mz RUNTIME010

cat > def_structs.mz <<'EOF'
fn collect(vals = [1, 2], cfg = { mode: "fast" }) {
    return string(vals.len()) + ":" + cfg.mode
}
print(collect())
print(collect([9, 9, 9]))
EOF
run def_structs.mz
check "defaults: array and map literals" "2:fast
3:fast" "$OUT"

cat > def_order.mz <<'EOF'
fn f(a = 1, b) { return b }
EOF
run_expect_err "defaults: required after defaulted is parse error" def_order.mz PARSE001

# ============================================================
# Section 3 — variadic / rest parameters
# ============================================================
cat > rest_spec.mz <<'EOF'
fn log(level, ...items) {
    print(level)
    for item in items {
        print(item)
    }
}
log("INFO", "started", 10, true)
log("EMPTY")
EOF
run rest_spec.mz
check "rest: spec example" "INFO
started
10
true
EMPTY" "$OUT"

cat > rest_mixed.mz <<'EOF'
fn f(a, b = 2, ...rest) { return string(a) + "/" + string(b) + "/" + string(rest.len()) }
print(f(1))
print(f(1, 9))
print(f(1, 9, 8, 7))
EOF
run rest_mixed.mz
check "rest: combines with defaults" "1/2/0
1/9/0
1/9/2" "$OUT"

cat > rest_last.mz <<'EOF'
fn r(a, ...b, c) { return b }
EOF
run_expect_err "rest: must be last" rest_last.mz PARSE001

cat > rest_dup.mz <<'EOF'
fn r(...a, ...b) { return a }
EOF
run_expect_err "rest: only one allowed" rest_dup.mz PARSE001

# ============================================================
# Section 4 — string method aliases
# ============================================================
cat > alias_basic.mz <<'EOF'
print("ABC".to_lower())
print("abc".to_upper())
print("abc".to_uppercase())
print("AbC".to_lowercase())
print("hello".length())
print("".length())
print("héllo".to_upper())
EOF
run alias_basic.mz
# NOTE: casing is byte-wise (ASCII-only) — same as the canonical upper()/lower()
# implementations the aliases dispatch to. Multi-byte letters pass through.
check "aliases: all five, ASCII + unicode + empty" "abc
ABC
ABC
abc
5
0
HéLLO" "$OUT"

cat > alias_receiver.mz <<'EOF'
print(5.to_lower())
EOF
run_expect_err "aliases: wrong receiver keeps type error" alias_receiver.mz RUNTIME004

# ============================================================
# Section 5 — safe navigation ?. and null coalescing ??
# ============================================================
cat > nav_basic.mz <<'EOF'
let m = { provider: null, name: "x" }
print(m?.provider)
print(m?.name)
print(m?.missing)
let cfg = {}
print(cfg?.provider?.model ?? "default-model")
print(m?.name ?? "fallback")
EOF
run nav_basic.mz
check "safe-nav: chains and missing keys" "null
x
null
default-model
x" "$OUT"

cat > nav_lazy.mz <<'EOF'
seen = [0]
fn bump() {
    seen[0] = seen[0] + 1
    return "side-effect"
}
let a = "present" ?? bump()
print(seen[0])
let b = null ?? bump()
print(seen[0])
print(a)
print(b)
EOF
run nav_lazy.mz
check "coalesce: right side is lazy" "0
1
present
side-effect" "$OUT"

cat > nav_falsy.mz <<'EOF'
print(false ?? "was-null")
print(0 ?? "was-null")
print("[" + ("" ?? "was-null") + "]")
EOF
run nav_falsy.mz
check "coalesce: false/0/empty-string are not null" "false
0
[]" "$OUT"

cat > nav_null_recv.mz <<'EOF'
let x = null
print(x?.anything ?? "safe")
EOF
run nav_null_recv.mz
check "safe-nav: null receiver yields null" "safe" "$OUT"

cat > nav_hard_err.mz <<'EOF'
let x = null
print(x.plain)
EOF
run_expect_err "safe-nav: plain . on null still errors" nav_hard_err.mz RUNTIME004

# ============================================================
# Section 6 — map.has consistent type errors
# ============================================================
cat > has_map.mz <<'EOF'
let m = { a: 1 }
print(m.has("a"))
print(m.has("b"))
EOF
run has_map.mz
check "map.has: works on maps" "true
false" "$OUT"

cat > has_int.mz <<'EOF'
print(5.has("a"))
EOF
run_expect_err "map.has: non-map receiver is a type error" has_int.mz RUNTIME004

# ============================================================
echo "lang_features: $PASS passed, $FAIL failed"
[ $FAIL -eq 0 ]
