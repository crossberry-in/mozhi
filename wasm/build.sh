#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# build.sh — assemble the Mozhi WebAssembly SDK into dist/
#
# Usage:
#   ./build.sh              full build: cargo (wasm32) + JS pipeline + sums
#   ./build.sh --js-only    JS pipeline only (glue, minify, checksums;
#                           reuses an existing dist/mozhi.wasm)
#   ./build.sh --skip-sums  stop before SHA256SUMS (used by release verify)
#   ./build.sh --clean      also remove the cargo target/ dir afterwards
#                           (combinable with the flags above)
#
# Environment:
#   MOZHI_WASM_VERSION      version stamped into the glue (default: package.json)
#
# Outputs (dist/):
#   mozhi.wasm  mozhi.js  mozhi.min.js  mozhi.mjs  mozhi.min.mjs
#   mozhi.d.ts  mozhi.worker.js  mozhi.css        (+ ./SHA256SUMS)
#
# Build reproducibility:
#   - versions are stamped from package.json only (MOZHI_WASM_VERSION can
#     override); package.json and Cargo.toml are checked for consistency,
#   - the full cargo build runs in CI (mz-docs/.github/workflows/release.yml)
#     or inside the crossberry-in/mozhi monorepo checkout — src/lib.rs pulls
#     the VM sources from ../../mozhi-fast/src via #[path] modules — so this
#     standalone tree supports the JS-only pipeline; dist/ ships prebuilt in
#     every release.
# ---------------------------------------------------------------------------
set -euo pipefail

cd "$(dirname "$0")"

GLUE_DIR="glue"
DIST_DIR="dist"
SDK_DIR="sdk"

# --- 0. Dependency validation + version sync --------------------------------
need() {
    command -v "$1" >/dev/null 2>&1 || {
        echo "ERROR: '$1' is required but was not found in PATH." >&2
        echo "       install it and re-run, e.g.: $2" >&2
        exit 1
    }
}
need node "https://nodejs.org (Node.js >= 18)"

NODE_MAJOR="$(node -p 'process.versions.node.split(".")[0]')"
if [ "${NODE_MAJOR}" -lt 18 ]; then
    echo "ERROR: Node.js >= 18 required, found ${NODE_MAJOR}." >&2
    exit 1
fi

check_version_sync() {
    PKG_VER="$(node -p "require('./package.json').version")"
    CARGO_VER="$(sed -n 's/^version = "\([^"]*\)"/\1/p' Cargo.toml | head -n 1)"
    if [ -n "${CARGO_VER}" ] && [ "${PKG_VER}" != "${CARGO_VER}" ]; then
        echo "ERROR: version mismatch — package.json=${PKG_VER}, Cargo.toml=${CARGO_VER}." >&2
        echo "       keep both in sync before building a release." >&2
        exit 1
    fi
    echo "==> version sync ok (${PKG_VER})"
}

if [[ "${1:-}" != "--js-only" ]]; then
    need cargo "https://rustup.rs (rustup, then: rustup target add wasm32-unknown-unknown)"
fi
check_version_sync

VERSION_RAW="${MOZHI_WASM_VERSION:-$(node -p "require('./package.json').version")}"
VERSION="${VERSION_RAW#v}"
echo "==> mozhi-wasm build (version ${VERSION})"

# --- 1. WASM binary ---------------------------------------------------------
if [[ "${1:-}" != "--js-only" ]]; then
    echo "==> [1/5] cargo build --release --target wasm32-unknown-unknown"
    rustup target list --installed | grep -q wasm32-unknown-unknown || {
        rustup target add wasm32-unknown-unknown
    }
    MOZHI_WASM_VERSION="${VERSION}" cargo build --release --target wasm32-unknown-unknown
    mkdir -p "${DIST_DIR}"
    cp "target/wasm32-unknown-unknown/release/mozhi_wasm.wasm" "${DIST_DIR}/mozhi.wasm"
else
    echo "==> [1/5] skipping cargo build (--js-only)"
    test -f "${DIST_DIR}/mozhi.wasm" || {
        echo "ERROR: --js-only needs an existing ${DIST_DIR}/mozhi.wasm" >&2
        exit 1
    }
fi

# --- 2. Glue (version-stamped copies of the hand-written sources) -----------
echo "==> [2/5] stamping glue (v${VERSION}) into ${DIST_DIR}/"
for f in mozhi.js mozhi.mjs mozhi.worker.js mozhi.d.ts; do
    sed "s/__MOZHI_WASM_VERSION__/${VERSION}/g" "${GLUE_DIR}/$f" > "${DIST_DIR}/$f"
done
cp "${GLUE_DIR}/mozhi.css" "${DIST_DIR}/mozhi.css"

# --- 3. Minified builds (esbuild) -------------------------------------------
echo "==> [3/5] minifying with esbuild"
run_esbuild() {
    if command -v esbuild >/dev/null 2>&1; then
        esbuild "$@"
    else
        npx --yes "esbuild@^0.25.0" "$@"
    fi
}
run_esbuild "${DIST_DIR}/mozhi.js" --minify --target=es2018 \
    --outfile="${DIST_DIR}/mozhi.min.js" --log-level=warning
run_esbuild "${DIST_DIR}/mozhi.mjs" --minify --format=esm --target=es2018 \
    --outfile="${DIST_DIR}/mozhi.min.mjs" --log-level=warning

# --- 4. Artifact validation --------------------------------------------------
echo "==> [4/5] validating artifacts"
EXPECTED=(
    "${DIST_DIR}/mozhi.wasm" "${DIST_DIR}/mozhi.js" "${DIST_DIR}/mozhi.min.js"
    "${DIST_DIR}/mozhi.mjs" "${DIST_DIR}/mozhi.min.mjs" "${DIST_DIR}/mozhi.d.ts"
    "${DIST_DIR}/mozhi.worker.js" "${DIST_DIR}/mozhi.css"
    "${SDK_DIR}/mozhi-sdk.js" "${SDK_DIR}/mozhi-sdk.mjs" "${SDK_DIR}/mozhi-sdk.d.ts"
)
for f in "${EXPECTED[@]}"; do
    if [ ! -s "$f" ]; then
        echo "ERROR: artifact missing or empty: $f" >&2
        exit 1
    fi
done
# WASM binary must carry the real magic bytes "\0asm" (catches truncated
# downloads or HTML error pages masquerading as the binary).
WASM_MAGIC="$(head -c 4 "${DIST_DIR}/mozhi.wasm" | od -An -tx1 | tr -d ' \n')"
if [ "${WASM_MAGIC}" != "0061736d" ]; then
    echo "ERROR: ${DIST_DIR}/mozhi.wasm has invalid magic bytes (${WASM_MAGIC}) — not a WASM binary." >&2
    exit 1
fi
# Version stamp must have landed in the glue outputs.
if ! grep -q "${VERSION}" "${DIST_DIR}/mozhi.mjs"; then
    echo "ERROR: version ${VERSION} not stamped into ${DIST_DIR}/mozhi.mjs" >&2
    exit 1
fi
echo "==> artifacts ok"

# --- 5. Checksums ------------------------------------------------------------
if [[ "${1:-}" != "--skip-sums" ]]; then
    echo "==> [5/5] SHA256SUMS"
    {
        sha256sum "${DIST_DIR}/mozhi.wasm" "${DIST_DIR}/mozhi.js" "${DIST_DIR}/mozhi.min.js" \
            "${DIST_DIR}/mozhi.mjs" "${DIST_DIR}/mozhi.min.mjs" "${DIST_DIR}/mozhi.d.ts" \
            "${DIST_DIR}/mozhi.worker.js" "${DIST_DIR}/mozhi.css" \
            "${SDK_DIR}/mozhi-sdk.js" "${SDK_DIR}/mozhi-sdk.mjs" "${SDK_DIR}/mozhi-sdk.d.ts" |
            sed -E "s# (${DIST_DIR}|${SDK_DIR})/# \1/#"
    } > SHA256SUMS
    # sha256sum prints two-space separators; normalize to standard 'hash  path'.
    sed -i -E 's/^([0-9a-f]{64}) +/\1  /' SHA256SUMS
    # cd into this directory keeps the paths relative: sha256sum -c SHA256SUMS works here.
fi

# Optional cleanup (target/ is kept by default — CI caches it).
if [[ "${1:-}" == *--clean* ]]; then
    echo "==> cleaning target/"
    rm -rf target
fi

echo "==> done: $(ls "${DIST_DIR}")"
