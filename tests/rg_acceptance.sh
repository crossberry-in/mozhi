#!/usr/bin/env bash
# Registry manager — acceptance tests (live network, GitHub-hosted registry).
#
# Runs the six required acceptance commands end-to-end against the real
# demo registry mozhi-cb/mzpkg, plus install/uninstall of both package
# distribution styles (release-tag package + registry-relative package).
#
# Requires network access to raw.githubusercontent.com / api.github.com.
# For release-tag installs, set GITHUB_TOKEN to avoid the anonymous API
# rate limit (the token is never printed or persisted by the CLI).
#
# Run:  bash tests/rg_acceptance.sh

set -u
cd "$(dirname "$0")/.."
ROOT=$(pwd)
LAUNCH="$ROOT/npm/bin/mozhi.js"

PASS=0
FAIL=0
SBX=$(mktemp -d /tmp/mozhi-rg-accept.XXXXXX)
trap 'rm -rf "$SBX"' EXIT

ok()  { PASS=$((PASS+1)); echo "  accept: PASS — $1"; }
bad() { FAIL=$((FAIL+1)); echo "  accept: FAIL — $1"; }

mz() { HOME="$SBX/home" node "$LAUNCH" "$@"; }

echo "— [A1] mz i rg (help + configured registries) —"
out=$(mz i rg 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "configured registries"; then ok "[A1] mz i rg"; else bad "[A1] rc=$rc: $(echo "$out" | head -3 | tr '\n' '|')"; fi

echo "— [A2] mz i rg add mozhi-cb/mzpkg —"
out=$(mz i rg add mozhi-cb/mzpkg 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "registry added: mzpkg"; then ok "[A2] rg add mozhi-cb/mzpkg"; else bad "[A2] rc=$rc: $(echo "$out" | head -3 | tr '\n' '|')"; fi

echo "— [A3] mz i rg list —"
out=$(mz i rg list 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "mzpkg"; then ok "[A3] rg list shows mzpkg"; else bad "[A3] rc=$rc: $(echo "$out" | head -3 | tr '\n' '|')"; fi

echo "— [A4] mz i rg search Random —"
out=$(mz i rg search Random 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "Random"; then ok "[A4] rg search Random"; else bad "[A4] rc=$rc: $(echo "$out" | head -3 | tr '\n' '|')"; fi

echo "— bonus: install both distribution styles —"
out=$(mz install Random 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "installed: Random"; then ok "install Random (release tag v1.0.0 + checksum)"; else bad "install Random rc=$rc: $(echo "$out" | grep -v '^$' | head -3 | tr '\n' '|')"; fi
out=$(mz install hello 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "installed: hello"; then ok "install hello (registry-relative pkg)"; else bad "install hello rc=$rc: $(echo "$out" | grep -v '^$' | head -3 | tr '\n' '|')"; fi
out=$(mz uninstall hello 2>&1) && ok "uninstall hello" || bad "uninstall hello: $out"
out=$(mz uninstall Random 2>&1) && ok "uninstall Random" || bad "uninstall Random: $out"

echo "— [A5] mz i rg update —"
out=$(mz i rg update 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "updated: mzpkg"; then ok "[A5] rg update"; else bad "[A5] rc=$rc: $(echo "$out" | head -3 | tr '\n' '|')"; fi

echo "— [A6] mz i rg remove mzpkg —"
out=$(mz i rg remove mzpkg 2>&1); rc=$?
if [ "$rc" = "0" ] && echo "$out" | grep -qF "registry removed: mzpkg"; then ok "[A6] rg remove mzpkg"; else bad "[A6] rc=$rc: $(echo "$out" | head -3 | tr '\n' '|')"; fi

echo ""
echo "accept: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
