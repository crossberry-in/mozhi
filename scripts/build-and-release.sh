#!/usr/bin/env bash
# ============================================================
# build-and-release.sh — Build Mozhi locally and push to doc repo release
#
# This script runs on this machine, builds all binaries, and pushes
# them to the mozhi-doc repo's GitHub release.
#
# Usage:
#   ./build-and-release.sh              # build + push to doc repo
#   ./build-and-release.sh --local      # build only, no push
#   ./build-and-release.sh --tag v2.3.1 # specify tag
# ============================================================
set -euo pipefail

# Configuration
MOZHI_SRC="/home/user/mozhi-src"
DOC_REPO="crossberry-in/mozhi-doc"
GITHUB_TOKEN="${GITHUB_TOKEN:-}"
TAG="${1:-v2.7.0}"
PUSH="${PUSH:-yes}"

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
CYAN='\033[0;36m'
NC='\033[0m'

info()  { echo -e "${BLUE}ℹ${NC}  $*"; }
ok()    { echo -e "${GREEN}✓${NC}  $*"; }
warn()  { echo -e "${YELLOW}⚠${NC}  $*"; }
err()   { echo -e "${RED}✗${NC}  $*" >&2; }

# Parse args
LOCAL_ONLY=0
if [ "$TAG" == "--local" ]; then
    LOCAL_ONLY=1
    TAG=""
fi

# Determine version
if [ -z "$TAG" ]; then
    cd "$MOZHI_SRC"
    TAG=$(git describe --tags --always 2>/dev/null || echo "v2.3.1-dev")
fi
VERSION="${TAG#v}"
info "Building Mozhi $TAG (version $VERSION)"

# Create build directory
BUILD_DIR="/tmp/mozhi-build-$VERSION"
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR/release-assets"

cd "$MOZHI_SRC"

# ============================================================
# Step 1: Build C interpreter (native + cross with Zig if available)
# ============================================================
info "=== Step 1: Building C interpreter ==="

# Native build (current architecture)
info "  Native build..."
mkdir -p interpreter/build
gcc -O3 -I interpreter/include src/interpreter/src/*.c -o "$BUILD_DIR/release-assets/mozhi-interpreter-$(uname -m)" -lm 2>&1 || {
    warn "  Native build failed, trying without networking..."
    gcc -O3 -I interpreter/include -D MOZHI_NO_NETWORK interpreter/src/*.c -o "$BUILD_DIR/release-assets/mozhi-interpreter-$(uname -m)" -lm
}
ok "  Built mozhi-interpreter-$(uname -m)"

# Cross-compile with Zig if available
if command -v zig &>/dev/null || [ -d /tmp/zig-linux-x86_64-0.13.0 ]; then
    ZIG="${ZIG:-zig}"
    if [ -d /tmp/zig-linux-x86_64-0.13.0 ] && ! command -v zig &>/dev/null; then
        ZIG="/tmp/zig-linux-x86_64-0.13.0/zig"
    fi

    if command -v "$ZIG" &>/dev/null || [ -x "$ZIG" ]; then
        info "  Cross-compiling with Zig..."

        TARGETS=(
            "linux-x86_64:x86_64-linux-gnu"
            "linux-arm64:aarch64-linux-gnu"
            "alpine-x86_64:x86_64-linux-musl"
            "alpine-arm64:aarch64-linux-musl"
            "macos-x86_64:x86_64-macos"
            "macos-arm64:aarch64-macos"
            "windows-x86_64:x86_64-windows-gnu"
        )

        for entry in "${TARGETS[@]}"; do
            TARGET="${entry%%:*}"
            ZIG_TARGET="${entry##*:}"
            info "    → $TARGET ($ZIG_TARGET)"

            rm -f interpreter/build/*.o
            for f in interpreter/src/*.c; do
                $ZIG cc -target "$ZIG_TARGET" -O3 -I interpreter/include -c "$f" -o "interpreter/build/$(basename $f .c).o" 2>/dev/null || true
            done

            if [ ! -f interpreter/build/object.o ]; then
                $ZIG cc -target "$ZIG_TARGET" -O3 -I interpreter/include -D MOZHI_NO_NETWORK -c interpreter/src/object.c -o interpreter/build/object.o 2>/dev/null
            fi

            if [[ "$TARGET" == *"windows"* ]]; then
                $ZIG cc -target "$ZIG_TARGET" -O3 -s interpreter/build/*.o -o "$BUILD_DIR/release-assets/mozhi-interpreter-$TARGET.exe" -lm 2>/dev/null && ok "    ✓ $TARGET.exe"
            else
                $ZIG cc -target "$ZIG_TARGET" -O3 -s interpreter/build/*.o -o "$BUILD_DIR/release-assets/mozhi-interpreter-$TARGET" -lm 2>/dev/null && ok "    ✓ $TARGET"
            fi
        done
    else
        warn "  Zig not available — only native build"
    fi
else
    warn "  Zig not installed — only native build"
    info "  Install Zig for cross-compilation: https://ziglang.org/download/"
fi

# ============================================================
# Step 2: Build Go TUI
# ============================================================
info "=== Step 2: Building Go TUI ==="

if command -v go &>/dev/null; then
    cd "$MOZHI_SRC/cmd/mozhi-tui"

    GO_TARGETS=(
        "linux:amd64"
        "linux:arm64"
        "darwin:amd64"
        "darwin:arm64"
        "windows:amd64"
    )

    for entry in "${GO_TARGETS[@]}"; do
        GOOS="${entry%%:*}"
        GOARCH="${entry##*:}"
        info "  → $GOOS/$GOARCH"

        (
            export GOOS GOARCH CGO_ENABLED=0
            go build -ldflags="-s -w" -o "$BUILD_DIR/release-assets/mozhi-tui-${GOOS}-${GOARCH}" ./cmd/ 2>/dev/null
        )

        if [ "$GOOS" = "windows" ]; then
            mv "$BUILD_DIR/release-assets/mozhi-tui-${GOOS}-${GOARCH}" "$BUILD_DIR/release-assets/mozhi-tui-${GOOS}-${GOARCH}.exe" 2>/dev/null
        fi
        ok "  ✓ mozhi-tui-${GOOS}-${GOARCH}"
    done
    cd "$MOZHI_SRC"
else
    warn "  Go not installed — skipping TUI build"
fi

# ============================================================
# Step 3: Build Rust package manager & compiler
# ============================================================
info "=== Step 3: Building Rust components ==="

if command -v cargo &>/dev/null; then
    # Build package manager
    info "  Building package manager..."
    cd "$MOZHI_SRC/package"
    cargo build --release 2>&1 | tail -3
    if [ -f target/release/mozhi-package ]; then
        cp target/release/mozhi-package "$BUILD_DIR/release-assets/mozhi-pkg-linux-$(uname -m)"
        ok "  ✓ mozhi-pkg"
    fi
    cd "$MOZHI_SRC"

    # Build compiler
    info "  Building compiler..."
    cd "$MOZHI_SRC/compiler/main"
    cargo build --release 2>&1 | tail -3 || true
    if [ -f ../../target/release/mozhi ]; then
        cp ../../target/release/mozhi "$BUILD_DIR/release-assets/mozhi-compiler-linux-$(uname -m)"
        ok "  ✓ mozhi-compiler"
    fi
    cd "$MOZHI_SRC"
else
    warn "  Rust not installed — skipping Rust build"
fi

# ============================================================
# Step 4: Create source archive
# ============================================================
info "=== Step 4: Creating source archive ==="

tar --exclude='.git' \
    --exclude='target' \
    --exclude='interpreter/build' \
    --exclude='node_modules' \
    --exclude='*.o' \
    -czf "$BUILD_DIR/release-assets/mozhi-source-$VERSION.tar.gz" \
    -C "$MOZHI_SRC" .
ok "  ✓ mozhi-source-$VERSION.tar.gz"

# ============================================================
# Step 5: Generate checksums
# ============================================================
info "=== Step 5: Generating checksums ==="
cd "$BUILD_DIR/release-assets"
sha256sum * > checksums-sha256.txt
ok "  ✓ checksums-sha256.txt"

# Show what we built
echo ""
echo "=== Built artifacts ==="
ls -la "$BUILD_DIR/release-assets/"

# ============================================================
# Step 6: Push to doc repo release (if not --local)
# ============================================================
if [ "$LOCAL_ONLY" -eq 1 ]; then
    info "Local-only mode — skipping push"
    info "Artifacts are in: $BUILD_DIR/release-assets/"
    exit 0
fi

if [ -z "$GITHUB_TOKEN" ]; then
    err "GITHUB_TOKEN is required for publishing. Export it securely; do not hardcode it."
    exit 1
fi

info "=== Step 6: Pushing to doc repo release ($DOC_REPO) ==="

# Check if release exists, create if not
info "  Checking for existing release $TAG..."
RELEASE_RESPONSE=$(curl -s -H "Authorization: token $GITHUB_TOKEN" \
    "https://api.github.com/repos/$DOC_REPO/releases/tags/$TAG")

RELEASE_ID=$(echo "$RELEASE_RESPONSE" | python3 -c "import json, sys; d=json.load(sys.stdin); print(d.get('id', ''))" 2>/dev/null || echo "")

if [ -n "$RELEASE_ID" ]; then
    info "  Release exists (ID: $RELEASE_ID) — deleting old assets..."
    # Delete existing assets
    ASSETS=$(curl -s -H "Authorization: token $GITHUB_TOKEN" \
        "https://api.github.com/repos/$DOC_REPO/releases/$RELEASE_ID/assets" \
        | python3 -c "import json, sys; [print(a['id']) for a in json.load(sys.stdin)]" 2>/dev/null)
    for asset_id in $ASSETS; do
        curl -s -X DELETE -H "Authorization: token $GITHUB_TOKEN" \
            "https://api.github.com/repos/$DOC_REPO/releases/assets/$asset_id" >/dev/null
    done
else
    info "  Creating new release $TAG..."
    CREATE_RESPONSE=$(curl -s -X POST \
        -H "Authorization: token $GITHUB_TOKEN" \
        -H "Accept: application/vnd.github+json" \
        "https://api.github.com/repos/$DOC_REPO/releases" \
        -d "{
            \"tag_name\": \"$TAG\",
            \"target_commitish\": \"main\",
            \"name\": \"Mozhi $TAG (Binaries)\",
            \"body\": \"Pre-built Mozhi binaries for $TAG\\n\\nSource: $MOZHI_SRC\\n\",
            \"draft\": false,
            \"prerelease\": false
        }")
    RELEASE_ID=$(echo "$CREATE_RESPONSE" | python3 -c "import json, sys; d=json.load(sys.stdin); print(d.get('id', ''))" 2>/dev/null)
    if [ -z "$RELEASE_ID" ]; then
        err "  Failed to create release"
        echo "$CREATE_RESPONSE" | head -5
        exit 1
    fi
    ok "  Created release (ID: $RELEASE_ID)"
fi

# Upload each asset
UPLOAD_URL="https://uploads.github.com/repos/$DOC_REPO/releases/$RELEASE_ID/assets"
UPLOADED=0
FAILED=0

for f in "$BUILD_DIR/release-assets"/*; do
    [ -f "$f" ] || continue
    fname=$(basename "$f")
    info "  Uploading $fname..."

    RESPONSE=$(curl -s -X POST \
        -H "Authorization: token $GITHUB_TOKEN" \
        -H "Accept: application/vnd.github+json" \
        -H "Content-Type: application/octet-stream" \
        --data-binary @"$f" \
        "$UPLOAD_URL?name=$fname")

    if echo "$RESPONSE" | python3 -c "import json, sys; d=json.load(sys.stdin); sys.exit(0 if 'name' in d else 1)" 2>/dev/null; then
        ok "    ✓ $fname uploaded"
        UPLOADED=$((UPLOADED + 1))
    else
        warn "    ✗ $fname failed"
        FAILED=$((FAILED + 1))
    fi
done

echo ""
echo "============================================================"
echo "  BUILD & RELEASE COMPLETE"
echo "============================================================"
echo "  Tag:       $TAG"
echo "  Uploaded:  $UPLOADED files"
echo "  Failed:    $FAILED files"
echo "  Repo:      $DOC_REPO"
echo "  URL:       https://github.com/$DOC_REPO/releases/tag/$TAG"
echo "  Local:     $BUILD_DIR/release-assets/"
echo "============================================================"
