#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# build.sh — assemble the Mozhi WebAssembly SDK into wasm/dist/
#
# Usage:
#   ./build.sh              full build: cargo (wasm32) + JS pipeline + sums
#   ./build.sh --js-only    JS pipeline only (glue, minify, checksums)
#   ./build.sh --skip-sums  stop before SHA256SUMS (used by release verify)
#
# Environment:
#   MOZHI_WASM_VERSION      version stamped into the glue (default: package.json)
#
# Outputs (dist/):
#   mozhi.wasm  mozhi.js  mozhi.min.js  mozhi.mjs  mozhi.min.mjs
#   mozhi.d.ts  mozhi.worker.js  mozhi.css        (+ ../SHA256SUMS)
#
# The real build runs in CI (mz-docs/.github/workflows/release.yml), which
# installs Rust + the wasm32-unknown-unknown std and Node + esbuild first.
# ---------------------------------------------------------------------------
set -euo pipefail

cd "$(dirname "$0")"

GLUE_DIR="glue"
DIST_DIR="dist"
SDK_DIR="sdk"

VERSION_RAW="${MOZHI_WASM_VERSION:-$(node -p "require('./package.json').version")}"
VERSION="${VERSION_RAW#v}"
echo "==> mozhi-wasm build (version ${VERSION})"

# --- 1. WASM binary ---------------------------------------------------------
if [[ "${1:-}" != "--js-only" ]]; then
    echo "==> [1/4] cargo build --release --target wasm32-unknown-unknown"
    rustup target list --installed | grep -q wasm32-unknown-unknown || {
        rustup target add wasm32-unknown-unknown
    }
    MOZHI_WASM_VERSION="${VERSION}" cargo build --release --target wasm32-unknown-unknown
    mkdir -p "${DIST_DIR}"
    cp "target/wasm32-unknown-unknown/release/mozhi_wasm.wasm" "${DIST_DIR}/mozhi.wasm"
else
    echo "==> [1/4] skipping cargo build (--js-only)"
    test -f "${DIST_DIR}/mozhi.wasm" || {
        echo "ERROR: --js-only needs an existing ${DIST_DIR}/mozhi.wasm" >&2
        exit 1
    }
fi

# --- 2. Glue (version-stamped copies of the hand-written sources) -----------
echo "==> [2/4] stamping glue (v${VERSION}) into ${DIST_DIR}/"
for f in mozhi.js mozhi.mjs mozhi.worker.js mozhi.d.ts; do
    sed "s/__MOZHI_WASM_VERSION__/${VERSION}/g" "${GLUE_DIR}/$f" > "${DIST_DIR}/$f"
done
cp "${GLUE_DIR}/mozhi.css" "${DIST_DIR}/mozhi.css"

# --- 3. Minified builds (esbuild) -------------------------------------------
echo "==> [3/4] minifying with esbuild"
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

# --- 4. Checksums ------------------------------------------------------------
if [[ "${1:-}" != "--skip-sums" ]]; then
    echo "==> [4/4] SHA256SUMS"
    {
        sha256sum "${DIST_DIR}/mozhi.wasm" "${DIST_DIR}/mozhi.js" "${DIST_DIR}/mozhi.min.js" \
            "${DIST_DIR}/mozhi.mjs" "${DIST_DIR}/mozhi.min.mjs" "${DIST_DIR}/mozhi.d.ts" \
            "${DIST_DIR}/mozhi.worker.js" "${DIST_DIR}/mozhi.css" \
            "${SDK_DIR}/mozhi-sdk.js" "${SDK_DIR}/mozhi-sdk.mjs" "${SDK_DIR}/mozhi-sdk.d.ts" |
            sed -E "s# (${DIST_DIR}|${SDK_DIR})/# \1/#"
    } > SHA256SUMS
    # sha256sum prints two-space separators; normalize to standard 'hash  path'.
    sed -i -E 's/^([0-9a-f]{64}) +/\1  /' SHA256SUMS
    # cd into wasm/ keeps the paths relative: sha256sum -c SHA256SUMS works here.
fi

echo "==> done: $(ls "${DIST_DIR}")"
