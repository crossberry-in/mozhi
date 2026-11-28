#!/usr/bin/env bash
# Assemble the npm tarball without publishing it.
#
#   bash npm/build-package.sh [v<version>]
#   MOZHI_BINARY_DIR=/path/to/built/assets bash npm/build-package.sh v3.10.0
#
# Default: download checksum-verified interpreter assets from mozhi-doc.
# Local assets: mozhi-interpreter-linux-{x86_64,arm64} (or mozhi-linux-*).
# Local mode creates checksums from the supplied build outputs; it never
# downloads old binaries to silently fill a missing architecture.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PKG_VERSION=$(node -p "require('$ROOT/npm/package.json').version")
VERSION_TAG="${1:-v$PKG_VERSION}"
if [ "${VERSION_TAG#v}" != "$PKG_VERSION" ]; then
    echo "version mismatch: requested $VERSION_TAG, npm/package.json is $PKG_VERSION" >&2
    exit 1
fi
OUT="$ROOT/npm/dist"
mkdir -p "$OUT"
STAGE=$(mktemp -d "$OUT/stage.XXXXXX")
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/bin" "$STAGE/lib"
cp "$ROOT/npm/package.json" "$ROOT/npm/README.md" "$ROOT/npm/registry.json" "$STAGE/"
cp "$ROOT/LICENSE" "$STAGE/LICENSE"
cp "$ROOT/npm/bin/mozhi.js" "$STAGE/bin/mozhi.js"
# Include nested templates and assets, not just top-level JavaScript files.
cp -R "$ROOT/npm/lib/." "$STAGE/lib/"

if [ -z "${MOZHI_BINARY_DIR:-}" ]; then
    BASE="https://github.com/crossberry-in/mozhi-doc/releases/download/$VERSION_TAG"
    curl -fsSL --max-time 60 "$BASE/checksums-sha256.txt" -o "$STAGE/release-checksums.txt"
fi
: > "$STAGE/checksums-sha256.txt"
for arch in x86_64 arm64; do
    asset="mozhi-interpreter-linux-$arch"
    name="mozhi-linux-$arch"
    if [ -n "${MOZHI_BINARY_DIR:-}" ]; then
        source="$MOZHI_BINARY_DIR/$asset"
        [ -f "$source" ] || source="$MOZHI_BINARY_DIR/$name"
        if [ ! -s "$source" ]; then echo "missing local binary: $asset" >&2; exit 1; fi
        cp "$source" "$STAGE/bin/$name"
    else
        curl -fsSL --max-time 300 "$BASE/$asset" -o "$STAGE/bin/$name"
        want=$(awk -v a="$asset" -v n="$name" '$2 == a || $2 == n { print $1 }' "$STAGE/release-checksums.txt")
        if ! [[ "$want" =~ ^[[:xdigit:]]{64}$ ]]; then
            echo "missing or ambiguous release checksum for $asset" >&2; exit 1
        fi
        have=$(sha256sum "$STAGE/bin/$name" | awk '{print $1}')
        if [ "${have,,}" != "${want,,}" ]; then echo "checksum mismatch: $asset" >&2; exit 1; fi
    fi
    chmod 755 "$STAGE/bin/$name"
    (cd "$STAGE" && sha256sum "bin/$name") >> "$STAGE/checksums-sha256.txt"
done
rm -f "$STAGE/release-checksums.txt"
chmod 755 "$STAGE/bin/mozhi.js"
# npm pack uses the staged package version; never select an older tarball.
(cd "$STAGE" && npm pack --ignore-scripts --pack-destination "$OUT")
TGZ="$OUT/crossberryweb-mozhi-$PKG_VERSION.tgz"
test -s "$TGZ"
echo "Built (not published): $TGZ"
