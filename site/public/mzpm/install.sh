#!/bin/sh
# mzpm Cloud installer — installs the mzpm CLI (and its mpm alias) into
# ~/.mz/bin and adds it to your PATH. Never requires root.
#
#   curl -fsSL https://cbmozhi.netlify.app/mzpm/install.sh | sh
#
# The downloaded archive is verified against the registry's published
# SHA-256 checksum list before anything is installed. Override knobs:
#   MZPM_DIST_URL      (default https://cbmozhi.netlify.app/mzpm/dist)
#   MZPM_DIST_VERSION  (default 1.0.0)
#   MZPM_HOME          (default ~/.mz)
set -eu

DIST_URL="${MZPM_DIST_URL:-https://cbmozhi.netlify.app/mzpm/dist}"
DIST_VERSION="${MZPM_DIST_VERSION:-1.0.0}"
MZ_HOME="${MZPM_HOME:-$HOME/.mz}"
BIN_DIR="$MZ_HOME/bin"

msg()  { printf '%s\n' "$*"; }
fail() { printf 'mzpm installer: %s\n' "$*" >&2; exit 1; }

command_exists() { command -v "$1" >/dev/null 2>&1; }

fetch() {
  if command_exists curl; then
    curl -fsSL "$1" -o "$2" || return 1
  elif command_exists wget; then
    wget -qO "$2" "$1" || return 1
  else
    fail "need curl or wget to download the mzpm CLI"
  fi
}

# ---- platform ----------------------------------------------------------
OS="$(uname -s 2>/dev/null || echo unknown)"
ARCH_RAW="$(uname -m 2>/dev/null || echo unknown)"

case "$ARCH_RAW" in
  x86_64|amd64|AMD64) ARCH=amd64 ;;
  aarch64|arm64|ARM64) ARCH=arm64 ;;
  *) fail "unsupported architecture '$ARCH_RAW' — supported: x86_64, arm64 (Linux/macOS) and x86_64 (Windows)" ;;
esac

case "$OS" in
  Linux)  [ "$ARCH" = "amd64" ] && TRIPLE="x86_64-unknown-linux-musl" || TRIPLE="arm64-unknown-linux-musl" ;;
  Darwin) [ "$ARCH" = "amd64" ] && TRIPLE="x86_64-apple-darwin" || TRIPLE="arm64-apple-darwin" ;;
  MINGW*|MSYS*|CYGWIN*|Windows)
    [ "$ARCH" = "amd64" ] || fail "Windows support is x86_64 only"
    TRIPLE="x86_64-pc-windows-msvc" ;;
  *) fail "unsupported platform '$OS' — supported: Linux, macOS, Windows" ;;
esac

ARCHIVE="mzpm-$TRIPLE.tar.gz"
[ "$TRIPLE" = "x86_64-pc-windows-msvc" ] && ARCHIVE="mzpm-$TRIPLE.zip"

# ---- download + verify -------------------------------------------------
WORK="$(mktemp -d "${TMPDIR:-/tmp}/mzpm-install.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT INT TERM

msg "installing mzpm $DIST_VERSION for $TRIPLE ..."
fetch "$DIST_URL/$DIST_VERSION/$ARCHIVE" "$WORK/$ARCHIVE" \
  || fail "cannot download $DIST_URL/$DIST_VERSION/$ARCHIVE"
fetch "$DIST_URL/$DIST_VERSION/checksums-sha256.txt" "$WORK/checksums-sha256.txt" \
  || fail "cannot download checksums-sha256.txt"

WANT="$(awk -v f="$ARCHIVE" '$2 == f {print $1; exit}' "$WORK/checksums-sha256.txt")"
[ -n "$WANT" ] || fail "no checksum entry for $ARCHIVE — refusing to install an unverified artifact"

if command_exists sha256sum; then
  GOT="$(sha256sum "$WORK/$ARCHIVE" | cut -d' ' -f1)"
elif command_exists shasum; then
  GOT="$(shasum -a 256 "$WORK/$ARCHIVE" | cut -d' ' -f1)"
elif command_exists openssl; then
  GOT="$(openssl dgst -sha256 -r "$WORK/$ARCHIVE" | cut -d' ' -f1)"
else
  fail "need sha256sum, shasum or openssl to verify the download"
fi

if [ "$GOT" != "$WANT" ]; then
  fail "checksum mismatch for $ARCHIVE (want $WANT, got $GOT) — download corrupted or tampered"
fi
msg "checksum verified  sha256:$GOT"

# ---- extract + install -------------------------------------------------
mkdir -p "$BIN_DIR"
if [ "$TRIPLE" = "x86_64-pc-windows-msvc" ]; then
  if command_exists unzip; then
    (cd "$WORK" && unzip -oq "$ARCHIVE" -d stage)
  else
    fail "need unzip to extract the Windows archive (or download mzpm-$TRIPLE.zip manually)"
  fi
  mv "$WORK/stage/mzpm.exe" "$BIN_DIR/mzpm.exe"
  mv "$WORK/stage/mpm.exe" "$BIN_DIR/mpm.exe"
else
  tar -xzf "$WORK/$ARCHIVE" -C "$WORK"
  [ -f "$WORK/mzpm" ] || fail "archive layout unexpected (no mzpm binary) — aborting"
  mv "$WORK/mzpm" "$BIN_DIR/mzpm"
  if [ -f "$WORK/mpm" ]; then
    mv "$WORK/mpm" "$BIN_DIR/mpm"
  else
    cp "$BIN_DIR/mzpm" "$BIN_DIR/mpm"
  fi
  chmod 0755 "$BIN_DIR/mzpm" "$BIN_DIR/mpm"
fi
msg "installed: $BIN_DIR/mzpm (and mpm alias)"

# ---- PATH --------------------------------------------------------------
case ":$PATH:" in
  *":$BIN_DIR:"*) ;;
  *)
    PROFILE=""
    if [ -n "${ZSH_VERSION:-}" ] && [ -f "$HOME/.zshrc" ]; then PROFILE="$HOME/.zshrc"
    elif [ -n "${BASH_VERSION:-}" ] && [ -f "$HOME/.bashrc" ]; then PROFILE="$HOME/.bashrc"
    elif [ -f "$HOME/.profile" ]; then PROFILE="$HOME/.profile"
    fi
    if [ -n "$PROFILE" ] && ! grep -q "mzpm (added by install.sh)" "$PROFILE" 2>/dev/null; then
      printf '\n# mzpm (added by install.sh)\nexport PATH="$PATH:%s"\n' "$BIN_DIR" >> "$PROFILE"
      msg "added $BIN_DIR to PATH in $PROFILE (open a new shell to pick it up)"
    else
      msg "note: $BIN_DIR is not on your PATH — add it to your shell profile"
    fi
    ;;
esac

msg ""
msg "mzpm is ready. Verify with:"
msg "  $BIN_DIR/mzpm --version"
msg ""
msg "Then from any Mozhi project:"
msg "  mzpm init my-app && cd my-app && mzpm install json"
