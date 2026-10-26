#!/usr/bin/env bash
# ============================================================
# mz_alias_test.sh — 'mz' must behave exactly like 'mozhi'.
# The npm package installs both bin entries from the same launcher
# and install.sh symlinks mz -> mozhi; here we create the symlink
# in a temp bin dir and assert equivalence of the real commands.
# ============================================================
set -u
cd "$(dirname "$0")"
REALBIN="$(cd ../interpreter/build && pwd)/mozhi"
PASS=0
FAIL=0
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

check() {
    if [ "$2" -eq 0 ]; then PASS=$((PASS+1)); echo "  mz: $1"
    else FAIL=$((FAIL+1)); echo "  mz: FAIL — $1"; fi
}

mkdir -p "$TMP/bin"
ln -s "$REALBIN" "$TMP/bin/mozhi"
ln -s "$REALBIN" "$TMP/bin/mz"
export PATH="$TMP/bin:$PATH"

# 1. both commands exist and run
command -v mozhi >/dev/null && command -v mz >/dev/null
check "both 'mozhi' and 'mz' resolve on PATH" "$?"

# 2. identical version output
V1="$(mozhi --version 2>&1)"; V2="$(mz --version 2>&1)"
check "same --version output ($V1)" "$([ "$V1" = "$V2" ]; echo $?)"

# 3. identical --help
diff <(mozhi help 2>&1) <(mz help 2>&1) >/dev/null
check "same --help output" "$?"

# 4. run subcommand equivalence (success + exit code)
printf 'import math\necho(string(math.pow(2, 10)))\n' > "$TMP/ok.mz"
O1="$(mozhi run "$TMP/ok.mz" 2>&1)"; R1=$?
O2="$(mz run "$TMP/ok.mz" 2>&1)"; R2=$?
check "same 'run' output" "$([ "$O1" = "$O2" ]; echo $?)"
check "same 'run' exit code" "$([ "$R1" = "$R2" ]; echo $?)"
check "run output correct (1024)" "$([ "$O1" = "1024" ]; echo $?)"

# 5. error-path equivalence: same diagnostics for a broken file
printf 'echo(string(5 ^ 3))\n' > "$TMP/bad.mz"
E1="$(mozhi run "$TMP/bad.mz" 2>&1)"; X1=$?
E2="$(mz run "$TMP/bad.mz" 2>&1)"; X2=$?
check "same diagnostics for broken file" "$([ "$E1" = "$E2" ]; echo $?)"
check "same error exit code" "$([ "$X1" = "$X2" ]; echo $?)"
echo "$E2" | grep -q LEX001
check "diagnostics show stable codes via mz" "$?"

# 6. JSON mode equivalence
J1="$(mozhi --json run "$TMP/bad.mz" 2>&1)"; J2="$(mz --json run "$TMP/bad.mz" 2>&1)"
check "same --json diagnostics" "$([ "$J1" = "$J2" ]; echo $?)"

# 7. plain script invocation equivalence
P1="$(mozhi "$TMP/ok.mz" 2>&1)"; P2="$(mz "$TMP/ok.mz" 2>&1)"
check "same plain-script output" "$([ "$P1" = "$P2" ]; echo $?)"

# 8. conflict safety: a foreign 'mz' must not be touched by install.sh logic
#    (install.sh behavior is exercised in install_alias_test.sh on the doc repo;
#     here we assert the symlink shape we ship: same target as mozhi's launcher)
[ "$(readlink "$TMP/bin/mz")" = "$(readlink "$TMP/bin/mozhi")" ]
check "mz and mozhi point to the same binary" "$?"

echo ""
echo "mz: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
