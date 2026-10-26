#!/usr/bin/env bash
# ============================================================
# Mozhi hash module + args() builtin — shell-level tests
#
# Covers what in-process assertions cannot: invalid-input paths
# abort with a diagnostic and nonzero exit, and args() reflects
# the words after the script path for both `mozhi run` and the
# default invocation.
#
# Usage: tests/hash_test.sh [path-to-mozhi-binary]
# Exit code 0 = all checks passed.
# ============================================================
set -u
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MOZHI_BIN="${1:-}"
if [ -z "$MOZHI_BIN" ]; then
    for CAND in "$SCRIPT_DIR/../interpreter/build/mozhi" "$(command -v mozhi || true)"; do
        if [ -n "$CAND" ] && [ -x "$CAND" ]; then MOZHI_BIN="$CAND"; break; fi
    done
fi
if [ -z "$MOZHI_BIN" ] || [ ! -x "$MOZHI_BIN" ]; then
    echo "hash_test: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0
check() { # check <name> <expected> <actual>
    if [ "$2" = "$3" ]; then
        PASS=$((PASS + 1))
    else
        FAIL=$((FAIL + 1))
        echo "FAIL: $1 (expected '$2', got '$3')"
    fi
}

# expect_reject <name> <script-body>: script must exit nonzero
expect_reject() {
    printf '%s\n' "$2" > "$TMP/neg.mz"
    if "$MOZHI_BIN" run "$TMP/neg.mz" >/dev/null 2>&1; then
        check "$1" "reject" "accept"
    else
        PASS=$((PASS + 1))
    fi
}

# --- in-language suite ---
if "$MOZHI_BIN" run "$SCRIPT_DIR/hash.test.mz" >/dev/null 2>&1; then
    PASS=$((PASS + 1))
else
    FAIL=$((FAIL + 1)); echo "FAIL: hash.test.mz assertions"
fi

# --- invalid-input rejection (must abort, not return garbage) ---
expect_reject "sha256(non-bytes)" 'import hash
echo(hash.sha256(true))'
expect_reject "hmac(byte-array with 256)" 'import hash
b = [300]
echo(hash.hmac_sha256(b, "x"))'
expect_reject "random_bytes(0)" 'import hash
echo(hash.random_bytes(0))'
expect_reject "random_bytes(65537)" 'import hash
echo(hash.random_bytes(65537))'
expect_reject "hkdf(length 0)" 'import hash
echo(hash.hkdf_sha256("ikm", "salt", "info", 0))'
expect_reject "hkdf(length 8161)" 'import hash
echo(hash.hkdf_sha256("ikm", "salt", "info", 8161))'
expect_reject "sha256(too few args)" 'import hash
echo(hash.sha256())'

# --- args() builtin ---
printf 'a = args()\necho(a.len())\n' > "$TMP/args1.mz"
check "args none (run form)" "0" "$("$MOZHI_BIN" run "$TMP/args1.mz")"
printf 'a = args()\necho(string(a.len()) + ":" + a[0] + ":" + a[1])\n' > "$TMP/args2.mz"
check "args two (run form)" "2:x:y" "$("$MOZHI_BIN" run "$TMP/args2.mz" x y)"
printf 'a = args()\necho(string(a.len()) + ":" + a[0])\n' > "$TMP/args3.mz"
check "args one (default form)" "1:zz" "$("$MOZHI_BIN" "$TMP/args3.mz" zz)"
printf 'a = args()\necho(a.len())\n' > "$TMP/args0.mz"
check "args none (default form)" "0" "$("$MOZHI_BIN" "$TMP/args0.mz")"
# flags after the script belong to args, not the CLI
check "args flag-like" "2:--x:3" "$("$MOZHI_BIN" run "$TMP/args2.mz" --x 3)"

echo "hash_test: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
