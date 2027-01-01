#!/usr/bin/env bash
# Blood release-toolchain detection and MZX boundary checks.
# This does not claim that Blood itself emits an MZX ABI shared library.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TOOLS="$ROOT/scripts/mzx_release_tools.py"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

cat > "$WORK/blood.toml" <<'TOML'
[build]
language = "blood"
build_command = ["bash", "scripts/build-blood-mzx.sh"]
TOML

OUT="$(python3 "$TOOLS" detect-language "$WORK/blood.toml" 2>"$WORK/stderr")"
test "$OUT" = "blood"
test ! -s "$WORK/stderr"

cat > "$WORK/unknown.toml" <<'TOML'
[build]
language = "unknown-toolchain"
TOML
OUT="$(python3 "$TOOLS" detect-language "$WORK/unknown.toml" 2>"$WORK/unknown.stderr")"
test "$OUT" = "unknown-toolchain"
grep -q "set build_command explicitly" "$WORK/unknown.stderr"

echo "mzx Blood toolchain detection: PASS"
