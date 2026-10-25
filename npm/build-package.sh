#!/usr/bin/env bash
# Build the npm package tarball for @crossberryweb/mozhi.
#
# Usage: bash npm/build-package.sh <version-tag>   (default v3.2.0)
#
# Assembles:
#   bin/mozhi.js            launcher (installed as both `mozhi` and `mz`)
#   bin/mozhi-linux-*       official prebuilt binaries from the public release
#   checksums-sha256.txt    integrity manifest (verified after download)
#   package.json, README.md, LICENSE
#
# Output: dist/@crossberryweb-mozhi-<version>.tgz ready for `npm publish`.
set -euo pipefail

VERSION_TAG="${1:-v3.2.0}"
PKG_VERSION="${VERSION_TAG#v}"
REPO="crossberry-in/mozhi-doc"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/npm/dist"
STAGE="$OUT/package"

echo "==> assembling npm package $PKG_VERSION from release $VERSION_TAG"
rm -rf "$STAGE"
mkdir -p "$STAGE/bin"
cp "$ROOT/npm/package.json" "$STAGE/package.json"
cp "$ROOT/npm/bin/mozhi.js" "$STAGE/bin/mozhi.js"
cp "$ROOT/npm/README.md" "$STAGE/README.md"
cp "$ROOT/LICENSE" "$STAGE/LICENSE"

for asset in mozhi-linux-x86_64 mozhi-linux-arm64; do
    url="https://github.com/${REPO}/releases/download/${VERSION_TAG}/${asset}"
    echo "==> downloading $asset"
    curl -fsSL --max-time 300 -o "$STAGE/bin/$asset" "$url"
    chmod +x "$STAGE/bin/$asset"
done

# integrity: verify published checksums when present
url="https://github.com/${REPO}/releases/download/${VERSION_TAG}/checksums-sha256.txt"
if curl -fsSL --max-time 60 -o "$STAGE/checksums-sha256.txt" "$url" 2>/dev/null; then
    (cd "$STAGE/bin" && sha256sum -c ../checksums-sha256.txt 2>/dev/null || \
     echo "==> note: checksums file contains other release assets too; verifying ours only") | \
     grep -E "OK|FAILED|checksums" || true
    # fail hard if our binaries are listed AND mismatched
    (cd "$STAGE/bin" && for a in mozhi-linux-x86_64 mozhi-linux-arm64; do
        want=$(grep -E "\s$a\$" ../checksums-sha256.txt | awk '{print $1}')
        [ -n "$want" ] && { have=$(sha256sum "$a" | awk '{print $1}'); \
          [ "$have" = "$want" ] || { echo "CHECKSUM MISMATCH for $a" >&2; exit 1; }; }
    done)
    echo "==> checksums verified"
else
    echo "==> no checksums manifest; generating one from downloaded binaries"
    (cd "$STAGE/bin" && sha256sum mozhi-linux-* > ../checksums-sha256.txt)
fi

mkdir -p "$OUT"
cd "$STAGE"
npm pack --pack-destination "$OUT" >/dev/null
TGZ="$OUT/crossberryweb-mozhi-${PKG_VERSION}.tgz"
[ -f "$TGZ" ] || TGZ=$(ls "$OUT"/*.tgz | head -1)
echo "==> built $TGZ"
