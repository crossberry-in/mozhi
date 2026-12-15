#!/usr/bin/env bash
# Live acceptance test for the native registry manager — the six documented
# acceptance commands from docs/REGISTRY_MANAGER.md, run against the real
# mozhi-cb/mzpkg demo registry (network required), plus both distribution
# styles (release-tag install + registry-relative install).
#
# This is the exact flow that failed for install.sh users before 3.16.4:
#   mz i rg add mozhi-cb/mzpkg   -> PKG001 (no rg in the native binary)
# Now it must pass end to end.
#
# Run:  bash tests/rg_acceptance_native.sh
#       MZ_BIN=/path/to/mozhi bash tests/rg_acceptance_native.sh

set -u
cd "$(dirname "$0")/.."
ROOT=$(pwd)
MZ_BIN="${MZ_BIN:-$ROOT/interpreter/build/mozhi}"

if [ ! -x "$MZ_BIN" ]; then
    echo "rg-acceptance-native: interpreter binary not found at $MZ_BIN"
    echo "  build it first: make -C interpreter MOZHI_NATIVE=0"
    exit 1
fi

PASS=0
FAIL=0
SBX=$(mktemp -d /tmp/mozhi-rg-acceptance.XXXXXX)
WORK="$SBX/work"
mkdir -p "$WORK"
# optional token for runners whose anonymous api.github.com quota is exhausted
ACC_TOKEN_ENV=()
if [ -n "${ACCEPT_TOKEN:-}" ]; then ACC_TOKEN_ENV=("GITHUB_TOKEN=$ACCEPT_TOKEN"); fi

cleanup() { rm -rf "$SBX"; }
trap cleanup EXIT

ok()  { PASS=$((PASS+1)); echo "  rg-acceptance-native: $1"; }
bad() { FAIL=$((FAIL+1)); echo "  rg-acceptance-native: FAIL — $1"; }

# accept <desc> <expected-substring> <cmd...> — runs in $WORK with a clean HOME.
# ACCEPT_TOKEN (optional): exported as GITHUB_TOKEN when the runner's anonymous
# api.github.com quota is exhausted (CI sandboxes); a normal machine needs none.
accept() {
    local desc="$1" want="$2"
    shift 2
    local -a extra=()
    if [ -n "${ACCEPT_TOKEN:-}" ]; then extra+=("GITHUB_TOKEN=$ACCEPT_TOKEN"); fi
    local got
    got=$(cd "$WORK" && timeout 90 env -u GITHUB_TOKEN -u GH_TOKEN -u MOZHI_GH_TOKEN -u MOZHI_GITHUB_TOKEN \
          HOME="$SBX/home" MOZHI_HOME="$SBX/home/.mozhi" "${extra[@]}" \
          "$MZ_BIN" "$@" 2>&1)
    local rc=$?
    if [ "$rc" = 0 ] && printf '%s' "$got" | grep -q "$want"; then
        ok "$desc"
    else
        bad "$desc — want rc=0 + /$want/, got rc=$rc:"
        printf '%s\n' "$got" | head -6 | sed 's/^/      /'
    fi
}

cat > "$WORK/demo.mz" <<'EOF'
import Random as R
print(R.version())
EOF

echo "== live acceptance: mozhi-cb/mzpkg =="

accept "1. mz i rg add mozhi-cb/mzpkg" "registry added: mzpkg" i rg add mozhi-cb/mzpkg
accept "2. mz i rg list" "mzpkg" i rg list
accept "3. mz i rg search Random" "Random" i rg search Random
accept "4. mz install Random (release tag + checksum)" "installed Random" install Random
accept "4b. import the installed release package" "1.0.0" run "$WORK/demo.mz"
accept "5. mz install hello (registry-relative)" "installed: hello" install hello
accept "5b. uninstall hello" "uninstalled hello" uninstall hello
accept "5c. uninstall Random" "uninstalled Random" uninstall Random
# `mz i rg update` exits 1 while the upstream default-registry URL is broken;
# the mzpkg registry itself must still refresh
got=$(cd "$WORK" && timeout 90 env -u GITHUB_TOKEN -u GH_TOKEN -u MOZHI_GH_TOKEN -u MOZHI_GITHUB_TOKEN \
      HOME="$SBX/home" MOZHI_HOME="$SBX/home/.mozhi" "${ACC_TOKEN_ENV[@]}" \
      "$MZ_BIN" i rg update 2>&1); rc=$?
if printf '%s' "$got" | grep -q "updated: mzpkg"; then
    ok "6. mz i rg update (mzpkg refreshed, rc=$rc)"
else
    bad "6. mz i rg update — no mzpkg refresh:"; printf '%s\n' "$got" | head -4 | sed 's/^/      /'
fi
accept "7. mz i rg remove mzpkg" "registry removed" i rg remove mzpkg
accept "8. config clean afterwards" "configured registries (0 added + default)" i rg list

echo ""
echo "rg-acceptance-native: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
