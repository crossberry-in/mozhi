#!/bin/sh
# verify-and-run.sh — Example F: compile, seal, verify and execute a portable
# MZX package with an external host application.
#
# Flow (each step fails loudly):
#   1. mz build   -> portable package with SHA256 integrity seal
#   2. sha256sum  -> record the checksum in the dist manifest
#   3. mz verify  -> validate package structure, ABI and seal
#   4. mz inspect -> read the declared minimum runtime / ABI
#   5. c-package-runner -> the external C application loads and executes it
#
# Requirements on PATH: mz, sha256sum, cc (C runner built by the integration
# runner), cargo for the engine library.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
bindings=$(CDPATH= cd -- "$here/../.." && pwd)
repo=$(CDPATH= cd -- "$bindings/.." && pwd)
LIBDIR=$repo/target/release

MZ=${MZ:-mz}
RUNNER=${RUNNER:-/tmp/mozhi-integration/c-package-runner}

echo "== 1. build the portable package =="
"$MZ" build "$here/portable.mz" --format mzx --mode portable -o "$here/portable.mzx"

echo "== 2. record the integrity seal =="
"$MZ" verify "$here/portable.mzx" --digest > "$here/portable.sha256" 2>/dev/null \
  || sha256sum "$here/portable.mzx" | sed 's| .*/| |' > "$here/portable.sha256"
cat "$here/portable.sha256"

echo "== 3. verify the package =="
"$MZ" verify "$here/portable.mzx"

echo "== 4. read the declared runtime requirements =="
"$MZ" inspect "$here/portable.mzx" | head -1

echo "== 5. execute through the external C host =="
"$RUNNER" "$here/portable.mzx"
