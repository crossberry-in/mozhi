#!/bin/sh
# Mozhi official installer. This is the only public shell installer.
# Downloads data and a SHA256-verified native executable, never another script.
set -eu
umask 077
BASE=https://cbmz.netlify.app
OWNER=mozhi-official-distribution-v1
fail() { printf '%s\n' "Mozhi: $*" >&2; exit 1; }
for cmd in curl jq sha256sum od tr sed timeout getconf sort stat readlink mktemp flock cp mv grep find wc head cut ls cat ln id chmod rm uname mkdir rmdir; do command -v "$cmd" >/dev/null 2>&1 || fail "Required command missing: $cmd"; done
[ "$(uname -s)" = Linux ] || fail 'Only Linux is supported.'
case "$(uname -m)" in x86_64|amd64) ARCH=linux-x86_64; MACHINE=3e00 ;; aarch64|arm64) ARCH=linux-aarch64; MACHINE=b700 ;; *) fail 'Only ARM64 and x86_64 are supported.' ;; esac
case "${HOME:-}" in /*) ;; *) fail 'HOME must be an absolute user directory.' ;; esac
[ "$HOME" != / ] || fail 'HOME cannot be /.'
[ "$(printf '%s' "$HOME" | tr -d '\r\n')" = "$HOME" ] || fail 'Invalid HOME.'
BIN_DIR=$HOME/.local/bin
STORE=$HOME/.local/share/mozhi-distribution
LINK=$BIN_DIR/mz
TARGET=$STORE/current/mz
UID_NOW=$(id -u)
private_path() {
 p=$1
 while [ "$p" != / ]; do
  if [ -e "$p" ] || [ -L "$p" ]; then
   [ -d "$p" ] && [ ! -L "$p" ] || fail 'Redirected installation directory.'
   uid=$(stat -c %u "$p"); [ "$uid" = "$UID_NOW" ] || [ "$uid" = 0 ] || fail 'Untrusted directory owner.'
   mode=$(stat -c %a "$p"); case "$mode" in *[2367][0-7]|*[0-7][2367]) case "$mode" in 1???|3???|5???|7???) ;; *) fail 'Writable installation ancestor.' ;; esac ;; esac
  fi
  p=${p%/*}; [ -n "$p" ] || p=/
 done
}
regular() { [ -f "$1" ] && [ ! -L "$1" ] && [ "$(stat -c %u "$1")" = "$UID_NOW" ] && [ "$(stat -c %h "$1")" = 1 ] || fail 'Unowned, missing or redirected metadata/file.'; mode=$(stat -c %a "$1"); case "$mode" in *[2367][0-7]|*[0-7][2367]) fail 'Writable installation file.' ;; esac; }
valid_gen() { printf '%s\n' "$1" | grep -Eq '^releases/(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.[A-Za-z0-9]{8}$'; }
owned_link() {
 if [ -e "$LINK" ] || [ -L "$LINK" ]; then
  [ -L "$LINK" ] && [ "$(readlink "$LINK")" = "$TARGET" ] || fail 'Existing Mozhi preserved. This installer does not adopt legacy/native/foreign commands; inspect them and explicitly move their bin link yourself before switching distributions. No old release files should be deleted.'
  regular "$STORE/.owner"; [ "$(cat "$STORE/.owner")" = "$OWNER" ] || fail 'Unrecognized store owner.'
 fi
}
check_receipt() {
 generation=$1; valid_gen "$generation" || fail 'Invalid release path.'
 private_path "$STORE/$generation"
 for name in mz receipt.json metadata.json LICENSE; do regular "$STORE/$generation/$name"; done
 [ "$(find "$STORE/$generation" -mindepth 1 -maxdepth 1 | wc -l | tr -d ' ')" = 4 ] || fail 'Unknown files in candidate; nothing deleted.'
 hash=$(jq -er '.sha256 | select(test("^[a-f0-9]{64}$"))' "$STORE/$generation/receipt.json")
 printf '%s  %s\n' "$hash" "$STORE/$generation/mz" | sha256sum -c - >/dev/null || fail 'Installed binary integrity mismatch.'
 meta_hash=$(jq -er '.metadata_sha256 | select(test("^[a-f0-9]{64}$"))' "$STORE/$generation/receipt.json")
 legal_hash=$(jq -er '.license_sha256 | select(test("^[a-f0-9]{64}$"))' "$STORE/$generation/receipt.json")
 printf '%s  %s\n%s  %s\n' "$meta_hash" "$STORE/$generation/metadata.json" "$legal_hash" "$STORE/$generation/LICENSE" | sha256sum -c - >/dev/null || fail 'Modified release metadata or notices; nothing removed.'
}
atomic_link() { destination=$1; raw=$2; dir=${destination%/*}; scratch=$(mktemp -d "$dir/.mozhi-link.XXXXXXXX"); ln -s "$raw" "$scratch/link"; mv -Tf "$scratch/link" "$destination"; rmdir "$scratch"; }
recover_transaction() {
 [ -e "$STORE/.transaction.json" ] || return 0
 regular "$STORE/.transaction.json"
 [ "$(stat -c %s "$STORE/.transaction.json")" -le 4096 ] || fail 'Oversized recovery journal.'
 old=$(jq -er '.old | strings' "$STORE/.transaction.json"); new=$(jq -er '.new | strings' "$STORE/.transaction.json"); had_bin=$(jq -er '.had_bin | numbers' "$STORE/.transaction.json")
 [ -z "$old" ] || valid_gen "$old" || fail 'Invalid recovery generation.'
 valid_gen "$new" && [ "$new" != "$old" ] || fail 'Invalid recovery candidate.'
 case "$had_bin" in 0|1) ;; *) fail 'Invalid recovery bin state.' ;; esac
 if [ -e "$STORE/current" ] || [ -L "$STORE/current" ]; then [ -L "$STORE/current" ] || fail 'Foreign current file preserved.'; fi
 current=$(readlink "$STORE/current" 2>/dev/null || true)
 [ "$current" = "$new" ] || [ "$current" = "$old" ] || fail 'Current link changed; recovery blocked.'
 if [ -e "$LINK" ] || [ -L "$LINK" ]; then [ -L "$LINK" ] && [ "$(readlink "$LINK")" = "$TARGET" ] || fail 'Foreign bin destination preserved; recovery blocked.'; fi
 if [ -n "$old" ]; then check_receipt "$old"; atomic_link "$STORE/current" "$old"; else [ ! -L "$STORE/current" ] || rm "$STORE/current"; fi
 if [ "$had_bin" = 0 ] && [ -L "$LINK" ]; then rm "$LINK"; fi
 if [ -d "$STORE/$new" ]; then check_receipt "$new"; rm "$STORE/$new/mz" "$STORE/$new/receipt.json" "$STORE/$new/metadata.json" "$STORE/$new/LICENSE"; rmdir "$STORE/$new"; fi
 rm "$STORE/.transaction.json"
}
TEMP= STAGE= JOURNAL_TMP= LOCKED=0 COMMITTED=0
cleanup() {
 result=$?; trap - EXIT INT TERM
 if [ "$LOCKED" = 1 ] && [ "$COMMITTED" = 0 ] && [ -f "$STORE/.transaction.json" ]; then (recover_transaction) || result=1; fi
 if [ "$COMMITTED" = 0 ] && [ -n "$STAGE" ] && [ -d "$STAGE" ] && [ ! -f "$STORE/.transaction.json" ]; then rm -f "$STAGE/mz" "$STAGE/metadata.json" "$STAGE/receipt.json" "$STAGE/LICENSE"; rmdir "$STAGE" 2>/dev/null || true; fi
 [ -z "$JOURNAL_TMP" ] || rm -f "$JOURNAL_TMP"
 [ -z "$TEMP" ] || rm -rf "$TEMP"
 exit "$result"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
private_path "$BIN_DIR"; private_path "$STORE"; owned_link
# Recover an existing journal before network/preflight; an unavailable latest
# release must not prevent restoration after an interrupted activation.
if [ -e "$STORE/.transaction.json" ] || [ -L "$STORE/.transaction.json" ]; then
 regular "$STORE/.owner"; [ "$(cat "$STORE/.owner")" = "$OWNER" ] || fail 'Unrecognized recovery store.'
 if [ -e "$STORE/.lock" ] || [ -L "$STORE/.lock" ]; then regular "$STORE/.lock"; fi
 exec 9>>"$STORE/.lock"; flock -n 9 || fail 'Another installer is running.'; LOCKED=1
 recover_transaction
fi
mkdir -p "$HOME/.local/share"
TEMP=$(mktemp -d "$HOME/.local/share/.mozhi-preflight.XXXXXXXX")
get() { curl -q --proto '=https' --tlsv1.2 --fail --silent --show-error --connect-timeout 15 --max-time 120 --max-filesize "$3" "$BASE$1" -o "$2"; }
get /api/releases/latest "$TEMP/metadata.json" 98304
VERSION=$(jq -er '.version | select(test("^(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})$"))' "$TEMP/metadata.json")
jq -e --arg arch "$ARCH" '.status=="published" and (.files[$arch].filename==($arch+".bin")) and (.files[$arch].url==("/"+.version+"/"+$arch+".bin")) and (.license_notices|type=="string" and length>0)' "$TEMP/metadata.json" >/dev/null || fail 'Invalid release metadata.'
SHA=$(jq -er --arg arch "$ARCH" '.files[$arch].sha256 | select(test("^[a-f0-9]{64}$"))' "$TEMP/metadata.json")
SIZE=$(jq -er --arg arch "$ARCH" '.files[$arch].size | select(type=="number" and floor==. and .>=64 and .<=16777216)' "$TEMP/metadata.json")
MODE=$(jq -er '.runtime.smoke_mode | select(.=="run" or .=="file")' "$TEMP/metadata.json")
GLIBC_MIN=$(jq -er '.runtime.glibc_min | select(.=="2.34")' "$TEMP/metadata.json")
GLIBC=$(getconf GNU_LIBC_VERSION 2>/dev/null | sed -n 's/^glibc //p')
[ -n "$GLIBC" ] && [ "$(printf '%s\n%s\n' "$GLIBC_MIN" "$GLIBC" | sort -V | head -n 1)" = "$GLIBC_MIN" ] || fail 'GNU libc 2.34 or newer is required.'
get "/$VERSION/$ARCH.bin" "$TEMP/mz" 16777216
[ "$(stat -c %s "$TEMP/mz")" = "$SIZE" ] || fail 'Binary size mismatch.'
printf '%s  %s\n' "$SHA" "$TEMP/mz" | sha256sum -c - >/dev/null || fail 'SHA256 mismatch. Nothing executed or installed.'
ELF=$(od -An -tx1 -N20 "$TEMP/mz" | tr -d ' \n')
case "$ELF" in 7f454c46020101????????????????????0200$MACHINE|7f454c46020101????????????????????0300$MACHINE) ;; *) # Check fields separately to avoid fragile padding assumptions.
 [ "$(printf '%s' "$ELF" | cut -c1-14)" = 7f454c46020101 ] && [ "$(printf '%s' "$ELF" | cut -c37-40)" = "$MACHINE" ] || fail 'ELF architecture mismatch.'
 case "$(printf '%s' "$ELF" | cut -c33-36)" in 0200|0300) ;; *) fail 'ELF is not executable/PIE.' ;; esac ;; esac
chmod 700 "$TEMP/mz"
verify_runtime() {
 executable=$1
 if ! (ulimit -f 128; timeout 15 "$executable" --version </dev/null >"$TEMP/version.out" 2>"$TEMP/version.err"); then printf 'Expected Mozhi %s; actual stdout/stderr:\n' "$VERSION" >&2; head -c 4096 "$TEMP/version.out" >&2; head -c 4096 "$TEMP/version.err" >&2; fail 'Runtime version command failed.'; fi
 actual=$(cat "$TEMP/version.out"); [ -n "$actual" ] || actual=$(cat "$TEMP/version.err")
 parsed=$(printf '%s\n' "$actual" | sed -nE 's/^Mozhi( Native)?( version)? v?([0-9]+\.[0-9]+\.[0-9]+)( \([^()]*\))?\r?$/\3/p')
 [ "$parsed" = "$VERSION" ] || fail "Runtime version mismatch: expected $VERSION; actual $actual"
 printf 'echo("Mozhi installation verified")\n' > "$TEMP/check.mz"
 if [ "$MODE" = run ]; then (ulimit -f 128; timeout 15 "$executable" run "$TEMP/check.mz" </dev/null >"$TEMP/smoke.out" 2>"$TEMP/smoke.err"); else (ulimit -f 128; timeout 15 "$executable" "$TEMP/check.mz" </dev/null >"$TEMP/smoke.out" 2>"$TEMP/smoke.err"); fi
 output=$(head -c 4096 "$TEMP/smoke.out")
 [ "$output" = 'Mozhi installation verified' ] || fail 'Startup smoke test failed.'
}
verify_runtime "$TEMP/mz"
# Only verified bytes reach a managed store. Existing installations are untouched.
mkdir -p "$BIN_DIR" "$STORE"
private_path "$STORE"; private_path "$BIN_DIR"
if [ ! -e "$STORE/.owner" ]; then [ -z "$(ls -A "$STORE")" ] || fail 'Refusing to adopt a nonempty unowned store.'; printf '%s\n' "$OWNER" > "$STORE/.owner"; fi
regular "$STORE/.owner"; [ "$(cat "$STORE/.owner")" = "$OWNER" ] || fail 'Store ownership mismatch.'
if [ -e "$STORE/.lock" ] || [ -L "$STORE/.lock" ]; then regular "$STORE/.lock"; fi
if [ "$LOCKED" = 0 ]; then exec 9>>"$STORE/.lock"; flock -n 9 || fail 'Another installer is running.'; LOCKED=1; fi
recover_transaction
owned_link
if [ -e "$STORE/current" ] || [ -L "$STORE/current" ]; then [ -L "$STORE/current" ] || fail 'Foreign current file preserved.'; fi
OLD=$(readlink "$STORE/current" 2>/dev/null || true); HAD_BIN=0
if [ -n "$OLD" ]; then check_receipt "$OLD"; fi
if [ -L "$LINK" ]; then HAD_BIN=1; [ -n "$OLD" ] || fail 'Orphaned managed link.'; fi
mkdir -p "$STORE/releases"; private_path "$STORE/releases"
STAGE=$(mktemp -d "$STORE/releases/$VERSION.XXXXXXXX")
cp "$TEMP/mz" "$STAGE/mz"; cp "$TEMP/metadata.json" "$STAGE/metadata.json"
jq -r '.license_notices' "$TEMP/metadata.json" > "$STAGE/LICENSE"
jq --arg arch "$ARCH" '{version,architecture:$arch,sha256:.files[$arch].sha256,size:.files[$arch].size}' "$TEMP/metadata.json" > "$STAGE/receipt.json"
META_SHA=$(sha256sum "$STAGE/metadata.json" | cut -d ' ' -f 1)
LEGAL_SHA=$(sha256sum "$STAGE/LICENSE" | cut -d ' ' -f 1)
jq --arg m "$META_SHA" --arg l "$LEGAL_SHA" '. + {metadata_sha256:$m,license_sha256:$l}' "$STAGE/receipt.json" > "$TEMP/receipt.next"
cp "$TEMP/receipt.next" "$STAGE/receipt.json"
printf '%s  %s\n' "$SHA" "$STAGE/mz" | sha256sum -c - >/dev/null || fail 'Installed candidate SHA256 mismatch.'
verify_runtime "$STAGE/mz"
NEW=releases/${STAGE##*/}
JOURNAL_TMP=$(mktemp "$STORE/.journal.XXXXXXXX")
jq -n --arg old "$OLD" --arg new "$NEW" --argjson had_bin "$HAD_BIN" '{old:$old,new:$new,had_bin:$had_bin}' > "$JOURNAL_TMP"
mv -Tf "$JOURNAL_TMP" "$STORE/.transaction.json"
owned_link
atomic_link "$STORE/current" "$NEW"
if [ "$HAD_BIN" = 0 ]; then [ ! -e "$LINK" ] && [ ! -L "$LINK" ] || fail 'Unrelated bin destination appeared; activation rolled back.'; ln -s "$TARGET" "$LINK"; fi
rm "$STORE/.transaction.json"; COMMITTED=1
printf 'Installed verified Mozhi %s (%s) at %s\nPrevious releases and other installations were preserved.\n' "$VERSION" "$ARCH" "$LINK"
printf 'For this terminal: export PATH="$HOME/.local/bin:$PATH"; hash -r\n'
