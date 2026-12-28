#!/usr/bin/env bash
# ============================================================
# Stage 5 (tera mission) — self-hosted compiler driver CLI tests.
#
# Exercises the Pure-Mozhi compiler driver through its real CLI
# (selfhost/frontend/mzc.mz, run by the bootstrap interpreter):
#   check / build / export / verify (interchange + container dispatch)
#   build --format mzx               (MZX 2.0 program container)
#   inspect                          (container structural dump)
#   run                              (reference MIR evaluator)
#   build --format bin --mode native (frontend -> native backend -> cc)
#
# Differential checks (all frozen-ground-truth based, per
# docs/SELFHOST_POLICY.md §6):
#   - driver-built container byte-identical with the frozen production
#     container (same container name required)
#   - `mzc run` output == the bootstrap interpreter running the same
#     source (observable behavior agreement)
#   - the driver-built native executable's output == the bootstrap
#     interpreter's output for the same source (compiled-form agreement)
#
# Usage: tests/stage5_driver_cli.sh [path-to-mozhi-binary]
# Exit code 0 = all checks passed (skips are reported, never hidden).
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
    echo "stage5_cli: mozhi binary not found (build it first: make -C interpreter)"
    exit 1
fi

FE="$(cd "$SCRIPT_DIR/../selfhost/frontend" && pwd)"
# The driver's container verbs run inside the fs module's path sandbox
# (rooted at the invocation directory): artifacts must live under it.
# Documented limitation — see docs/tera/STAGE5_IMPLEMENTATION.md.
WORK="$FE/.stage5_tmp"
WREL=".stage5_tmp"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

PASS=0
FAIL=0
SKIP=0

ok()   { PASS=$((PASS+1)); echo "  ok: $1"; }
fail() { FAIL=$((FAIL+1)); echo "  FAIL: $1"; }
skip() { SKIP=$((SKIP+1)); echo "  skip: $1"; }

cd "$FE"

# --- 1. check: acceptance agrees with the production corpus --------------
if out=$("$MOZHI_BIN" mzc.mz check parity/p01_arith.mz 2>&1) && [ $? -eq 0 ]; then
    ok "check accepts a scalar-profile program"
else
    fail "check accepts a scalar-profile program (got: $out)"
fi

if "$MOZHI_BIN" mzc.mz check parity/p03_strings.mz >/dev/null 2>&1; then
    fail "check rejects p03 (string concat outside the scalar profile)"
else
    rc=$?
    if [ "$rc" -eq 1 ]; then ok "check rejects p03 with exit 1 (diagnostic failure)"
    else fail "check rejects p3 with wrong exit code $rc"; fi
fi

if "$MOZHI_BIN" mzc.mz bogus parity/p01_arith.mz >/dev/null 2>&1; then
    fail "unknown verb refused"
else
    rc=$?
    if [ "$rc" -eq 2 ]; then ok "unknown verb refused with exit 2 (CLI misuse)"
    else fail "unknown verb exit code $rc (expected 2)"; fi
fi

if "$MOZHI_BIN" mzc.mz check no_such_file.mz >/dev/null 2>&1; then
    fail "missing file refused"
else
    rc=$?
    if [ "$rc" -eq 1 ]; then ok "missing file refused with exit 1"
    else fail "missing file exit code $rc (expected 1)"; fi
fi

# --- 2. interchange build + verify ---------------------------------------
if "$MOZHI_BIN" mzc.mz build parity/p01_arith.mz -o "$WREL/p01.mir.json" >/dev/null 2>&1 \
   && [ -f "$WORK/p01.mir.json" ]; then
    ok "build emits an interchange document"
else
    fail "build emits an interchange document"
fi
if "$MOZHI_BIN" mzc.mz verify "$WREL/p01.mir.json" >/dev/null 2>&1; then
    ok "verify accepts the interchange document"
else
    fail "verify accepts the interchange document"
fi

# --- 3. MZX 2.0 container: build + byte-identity + verify + inspect -------
if "$MOZHI_BIN" mzc.mz build parity/p01_arith.mz --format mzx --name diffx-p01_arith -o "$WREL/p01.mzx" >/dev/null 2>&1 \
   && [ -f "$WORK/p01.mzx" ]; then
    ok "build --format mzx emits a container"
else
    fail "build --format mzx emits a container"
fi
if cmp -s "$WORK/p01.mzx" parity/mzx_oracle/p01_arith.mzx; then
    ok "driver-built container byte-identical with the frozen production container"
else
    fail "driver-built container byte-identical with the frozen production container"
fi
if "$MOZHI_BIN" mzc.mz verify "$WREL/p01.mzx" 2>&1 | grep -q "verified: MZX 2.0 container"; then
    ok "verify dispatches .mzx to the container reader"
else
    fail "verify dispatches .mzx to the container reader"
fi
if "$MOZHI_BIN" mzc.mz inspect "$WREL/p01.mzx" 2>&1 | grep -q "payload MIR: entry 0"; then
    ok "inspect dumps the container structure"
else
    fail "inspect dumps the container structure"
fi
if "$MOZHI_BIN" mzc.mz inspect "$WREL/p01.mir.json" >/dev/null 2>&1; then
    fail "inspect refuses a non-container"
else
    rc=$?
    if [ "$rc" -eq 1 ]; then ok "inspect refuses a non-container with exit 1"
    else fail "inspect non-container exit code $rc (expected 1)"; fi
fi

# tampered container must fail verification
python3 - "$WREL/p01.mzx" "$WREL/tampered.mzx" <<'PYEOF'
import sys
data = bytearray(open(sys.argv[1], 'rb').read())
data[300] = (data[300] + 7) % 256
open(sys.argv[2], 'wb').write(bytes(data))
PYEOF
if "$MOZHI_BIN" mzc.mz verify "$WREL/tampered.mzx" >/dev/null 2>&1; then
    fail "tampered container refused"
else
    ok "tampered container refused by the container verifier"
fi

# --- 4. run: observable behavior agreement with the bootstrap interpreter --
SUBSTRATE_OUT=$("$MOZHI_BIN" parity/p10_multi.mz 2>/dev/null)
DRIVER_OUT=$("$MOZHI_BIN" mzc.mz run parity/p10_multi.mz 2>/dev/null)
if [ "$SUBSTRATE_OUT" = "$DRIVER_OUT" ] && [ -n "$DRIVER_OUT" ]; then
    ok "run output agrees with the bootstrap interpreter (p10)"
else
    fail "run output agreement (p10): substrate=[$SUBSTRATE_OUT] driver=[$DRIVER_OUT]"
fi

# --- 5. native binary: build + compiled-form agreement ----------------------
cat > "$WORK/native_src.mz" <<'MZEOF'
let n = 10
let total = 0
let i = 0
while i < n {
    total = total + i
    i = i + 1
}
echo(total)
if total > 40 {
    echo("big")
} else {
    echo("small")
}
MZEOF
SUBSTRATE_OUT2=$("$MOZHI_BIN" "$WORK/native_src.mz" 2>/dev/null)
if command -v cc >/dev/null 2>&1; then
    if "$MOZHI_BIN" mzc.mz build "$WORK/native_src.mz" --format bin --mode native --target x86_64 -o "$WREL/native_app" >/dev/null 2>&1 \
       && [ -x "$WORK/native_app" ]; then
        ok "build --format bin --mode native produces an executable"
        NATIVE_OUT=$("$WORK/native_app" 2>/dev/null)
        if [ "$NATIVE_OUT" = "$SUBSTRATE_OUT2" ] && [ -n "$NATIVE_OUT" ]; then
            ok "native executable output agrees with the bootstrap interpreter ($NATIVE_OUT)"
        else
            fail "native executable output agreement: substrate=[$SUBSTRATE_OUT2] native=[$NATIVE_OUT]"
        fi
    else
        fail "build --format bin --mode native produces an executable"
    fi
else
    skip "native binary build (no cc in PATH — assembly path covered by diff_test)"
fi

echo ""
echo "stage5_cli: $PASS passed, $FAIL failed, $SKIP skipped"
if [ "$FAIL" -gt 0 ]; then exit 1; fi
exit 0
