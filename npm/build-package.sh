#!/usr/bin/env bash
# Build the npm package tarball for @crossberryweb/mozhi.
#
# Usage: bash npm/build-package.sh <version-tag>   (default v3.3.0)
#
# Assembles:
#   bin/mozhi.js            launcher (installed as both `mozhi` and `mz`)
#   lib/*.js                package manager modules (install/list/search/...)
#   registry.json           bundled registry snapshot (offline fallback)
#   bin/mozhi-linux-*       official prebuilt binaries from the public release
#   checksums-sha256.txt    integrity manifest (verified after download)
#   package.json, README.md, LICENSE
#
# Output: dist/@crossberryweb-mozhi-<version>.tgz ready for `npm publish`.
set -euo pipefail

VERSION_TAG="${1:-v3.3.0}"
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
mkdir -p "$STAGE/lib"
cp "$ROOT"/npm/lib/*.js "$STAGE/lib/"
cp "$ROOT/npm/registry.json" "$STAGE/registry.json"
cp "$ROOT/npm/README.md" "$STAGE/README.md"
cp "$ROOT/LICENSE" "$STAGE/LICENSE"

for asset in mozhi-interpreter-linux-x86_64 mozhi-interpreter-linux-arm64; do
    url="https://github.com/${REPO}/releases/download/${VERSION_TAG}/${asset}"
    echo "==> downloading $asset"
    curl -fsSL --max-time 300 -o "$STAGE/bin/$asset" "$url"
    chmod +x "$STAGE/bin/$asset"
    # launcher naming: mozhi-<platform>-<arch>
    short="${asset#mozhi-interpreter-}"
    mv "$STAGE/bin/$asset" "$STAGE/bin/mozhi-$short"
done

# integrity: verify published checksums when present
url="https://github.com/${REPO}/releases/download/${VERSION_TAG}/checksums-sha256.txt"
if curl -fsSL --max-time 60 -o "$STAGE/checksums-sha256.txt" "$url" 2>/dev/null; then
    # fail hard if our binaries are listed AND mismatched. The release manifest
    # lists assets under their release names (mozhi-interpreter-<plat>-<arch>);
    # staged files are renamed to the launcher names (mozhi-<plat>-<arch>),
    # so match either form. An entry-less binary is skipped, not fatal.
    (cd "$STAGE/bin" && for a in mozhi-linux-x86_64 mozhi-linux-arm64; do
        # '|| true': grep exits 1 when nothing matches, and under
        # set -o pipefail that would abort the whole script here.
        # a=mozhi-<plat>-<arch> -> release asset name mozhi-interpreter-<plat>-<arch>
        rel="mozhi-interpreter-${a#mozhi-}"
        want=$(grep -E " (${rel}|${a})\$" ../checksums-sha256.txt | awk '{print $1}' || true)
        if [ -n "$want" ]; then
            have=$(sha256sum "$a" | awk '{print $1}')
            if [ "$have" != "$want" ]; then
                echo "CHECKSUM MISMATCH for $a" >&2
                exit 1
            fi
            echo "==> checksum verified: $a"
        else
            echo "==> no manifest entry for $a (skipping verification)"
        fi
    done)
else
    echo "==> no checksums manifest; generating one from downloaded binaries"
    (cd "$STAGE/bin" && sha256sum mozhi-linux-x86_64 mozhi-linux-arm64 > ../checksums-sha256.txt)
fi

mkdir -p "$OUT"
cd "$STAGE"
npm pack --pack-destination "$OUT" >/dev/null
TGZ="$OUT/crossberryweb-mozhi-${PKG_VERSION}.tgz"
[ -f "$TGZ" ] || TGZ=$(ls "$OUT"/*.tgz | head -1)
echo "==> built $TGZ"
