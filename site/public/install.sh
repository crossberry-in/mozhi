#!/bin/sh
# Mozhi official installer. This is the only public shell installer.
# Downloads a SHA256-verified tar.gz via the Mozhi API, never another script.
set -eu
umask 077
LC_ALL=C; export LC_ALL
BASE=https://cbmz.netlify.app
OWNER=mozhi-official-distribution-v1
fail() { printf '%s\n' "Mozhi: $*" >&2; exit 1; }
for cmd in tar gzip curl sha256sum od tr sed timeout getconf sort stat readlink mktemp flock cp mv grep find wc head cut ls cat ln id chmod rm uname mkdir rmdir; do command -v "$cmd" >/dev/null 2>&1 || fail "Required command missing: $cmd"; done
[ "$(uname -s)" = Linux ] || fail 'Only Linux is supported.'
case "$(uname -m)" in x86_64|amd64) ARCH=linux-x86_64; MACHINE=3e00 ;; aarch64|arm64) ARCH=linux-aarch64; MACHINE=b700 ;; *) fail 'Only ARM64 and x86_64 are supported.' ;; esac
# Strict bounded JSON decoder. No eval, source, regex extraction of JSON,
# downloaded helpers, or external language runtime. od/tr are existing prerequisites.
json_parse() {
 case "$1" in metadata) json_limit=98304 ;; receipt|journal) json_limit=4096 ;; *) fail 'Unknown JSON schema.' ;; esac
 [ "$(stat -c %s "$2")" -le "$json_limit" ] || fail 'Oversized JSON document.'
 od -An -v -tu1 "$2" | tr -s ' \n' '\n' | json_document "$1" "$ARCH" "${3:-}"
}
json_bad() { fail 'Invalid JSON or installer metadata schema.'; }
json_next() {
 while IFS= read -r J_BYTE; do [ -z "$J_BYTE" ] || return 0; done
 J_BYTE=EOF
}
json_space() { while :; do case "$J_BYTE" in 9|10|13|32) json_next ;; *) return ;; esac; done; }
json_octet() {
 [ "$1" -ne 0 ] || json_bad
 J_ENCODED="${J_ENCODED}\0$(( $1 / 64 ))$(( $1 / 8 % 8 ))$(( $1 % 8 ))"
}
json_hex4() {
 J_U=0
 for J_I in 1 2 3 4; do
  json_next
  case "$J_BYTE" in
   4[89]|5[0-7]) J_H=$((J_BYTE - 48)) ;;
   6[5-9]|70) J_H=$((J_BYTE - 55)) ;;
   9[7-9]|10[0-2]) J_H=$((J_BYTE - 87)) ;;
   *) json_bad ;;
  esac
  J_U=$((J_U * 16 + J_H))
 done
}
json_codepoint() {
 if [ "$1" -lt 128 ]; then json_octet "$1"
 elif [ "$1" -lt 2048 ]; then json_octet "$((192 + $1 / 64))"; json_octet "$((128 + $1 % 64))"
 elif [ "$1" -lt 65536 ]; then json_octet "$((224 + $1 / 4096))"; json_octet "$((128 + $1 / 64 % 64))"; json_octet "$((128 + $1 % 64))"
 else json_octet "$((240 + $1 / 262144))"; json_octet "$((128 + $1 / 4096 % 64))"; json_octet "$((128 + $1 / 64 % 64))"; json_octet "$((128 + $1 % 64))"; fi
}
json_utf8() {
 J_MIN=128 J_MAX=191
 case "$J_BYTE" in
  19[4-9]|20[0-9]|21[0-9]|22[0-3]) J_LEFT=1 ;;
  224) J_LEFT=2 J_MIN=160 ;;
  22[5-9]|23[0-6]|238|239) J_LEFT=2 ;;
  237) J_LEFT=2 J_MAX=159 ;;
  240) J_LEFT=3 J_MIN=144 ;;
  24[1-3]) J_LEFT=3 ;;
  244) J_LEFT=3 J_MAX=143 ;;
  *) json_bad ;;
 esac
 json_octet "$J_BYTE"; json_next
 while [ "$J_LEFT" -gt 0 ]; do
  [ "$J_BYTE" != EOF ] && [ "$J_BYTE" -ge "$J_MIN" ] && [ "$J_BYTE" -le "$J_MAX" ] || json_bad
  json_octet "$J_BYTE"; json_next
  J_LEFT=$((J_LEFT - 1)); J_MIN=128 J_MAX=191
 done
}
json_string() {
 [ "$J_BYTE" = 34 ] || json_bad
 J_ENCODED=
 json_next
 while [ "$J_BYTE" != 34 ]; do
  case "$J_BYTE" in
   EOF|[0-9]|[12][0-9]|3[01]) json_bad ;;
   92)
    json_next
    case "$J_BYTE" in
     34|47|92) json_octet "$J_BYTE"; json_next ;;
     98) json_octet 8; json_next ;; 102) json_octet 12; json_next ;;
     110) json_octet 10; json_next ;; 114) json_octet 13; json_next ;; 116) json_octet 9; json_next ;;
     117)
      json_hex4; J_CP=$J_U; json_next
      if [ "$J_CP" -ge 55296 ] && [ "$J_CP" -le 56319 ]; then
       [ "$J_BYTE" = 92 ] || json_bad; json_next; [ "$J_BYTE" = 117 ] || json_bad
       json_hex4; [ "$J_U" -ge 56320 ] && [ "$J_U" -le 57343 ] || json_bad
       J_CP=$((65536 + (J_CP - 55296) * 1024 + J_U - 56320)); json_next
      elif [ "$J_CP" -ge 56320 ] && [ "$J_CP" -le 57343 ]; then json_bad; fi
      json_codepoint "$J_CP" ;;
     *) json_bad ;;
    esac ;;
   *)
    if [ "$J_BYTE" -lt 128 ]; then json_octet "$J_BYTE"; json_next; else json_utf8; fi ;;
  esac
 done
 # The sentinel retains trailing newlines in decoded license strings.
 J_TEXT=$(printf '%b.' "$J_ENCODED"); J_TEXT=${J_TEXT%.}
 json_next
}
json_match() {
 case "$1" in *'
'*|*"$(printf '\r')"*) json_bad ;; esac
 printf '%s\n' "$1" | grep -Eq "$2" || json_bad; }
json_version() { json_match "$1" '^(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})$'; }
json_hash() { json_match "$1" '^[a-f0-9]{64}$'; }
json_size() { json_match "$1" '^[1-9][0-9]{1,7}$'; [ "$1" -ge 64 ] && [ "$1" -le 16777216 ] || json_bad; }
json_accept() {
 case "$J_KIND:$1:$2" in
  metadata:root:object|metadata:root/files:object|metadata:root/runtime:object|receipt:root:object|journal:root:object) ;;
  metadata:root/files/*/executable:object) ;;
  metadata:root/files/linux-aarch64:object|metadata:root/files/linux-x86_64:object) J_A=${1##*/}; M_FILES="$M_FILES$J_A|" ;;
  metadata:root/version:string|receipt:root/version:string) json_version "$3"; M_VERSION=$3 ;;
  metadata:root/status:string) [ "$3" = published ] || json_bad ;;
  metadata:root/license_notices:string) [ -n "$3" ] || json_bad; [ "${#3}" -le 98304 ] || json_bad; printf '%s\n' "$3" > "$J_LICENSE" ;;
  metadata:root/channel:string) case "$3" in stable|experimental) ;; *) json_bad ;; esac ;;
  metadata:root/release_notes:string) [ "${#3}" -le 98304 ] || json_bad ;;
  metadata:root/release_date:string) json_match "$3" '^[0-9]{4}-[0-9]{2}-[0-9]{2}$' ;;
  metadata:root/publication_timestamp:string) json_match "$3" '^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}(\.[0-9]+)?Z$' ;;
  metadata:root/publication_timestamp:null) ;;
  metadata:root/architectures:array) M_HAS_ARCHES=1 ;;
  metadata:root/filenames:array) M_HAS_NAMES=1 ;;
  metadata:root/architectures/element:string|receipt:root/architecture:string)
   case "$3" in linux-aarch64|linux-x86_64) ;; *) json_bad ;; esac
   if [ "$J_KIND" = receipt ]; then [ "$3" = "$J_ARCH" ] || json_bad
   else case "$M_ARCHES" in *"|$3|"*) json_bad ;; esac; M_ARCHES="$M_ARCHES$3|"; fi ;;
  metadata:root/filenames/element:string)
   case "$3" in linux-aarch64.bin|linux-x86_64.bin|linux-aarch64.tar.gz|linux-x86_64.tar.gz) ;; *) json_bad ;; esac
   J_A=${3%.bin}; J_A=${J_A%.tar.gz}; case "$M_NAMES" in *"|$J_A|"*) json_bad ;; esac; M_NAMES="$M_NAMES$J_A|" ;;
  metadata:root/files/*/filename:string)
   J_A=${1#root/files/}; J_A=${J_A%%/*}; case "$3" in "$J_A.bin"|"$J_A.tar.gz") ;; *) json_bad ;; esac
   if [ "$J_A" = "$J_ARCH" ]; then M_FILENAME=$3; fi ;;
  metadata:root/files/*/url:string)
   J_A=${1#root/files/}; J_A=${J_A%%/*}
   json_match "$3" "^/(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})/$J_A\\.(bin|tar\\.gz)$"
   M_URLS="$M_URLS $3"
   if [ "$J_A" = "$J_ARCH" ]; then M_SELECTED_URL=$3; fi ;;
  metadata:root/files/*/format:string)
   [ "$3" = tar.gz ] || json_bad
   if [ "$1" = "root/files/$J_ARCH/format" ]; then M_FORMAT=$3; fi ;;
  metadata:root/files/*/executable/path:string)
   J_A=${1#root/files/}; J_A=${J_A%%/*}; [ "$3" = "mozhi/$J_A/bin/mz" ] || json_bad ;;
  metadata:root/files/*/executable/sha256:string)
   json_hash "$3"; if [ "$1" = "root/files/$J_ARCH/executable/sha256" ]; then M_EX_SHA=$3; fi ;;
  metadata:root/files/*/executable/size:number)
   json_size "$3"; if [ "$1" = "root/files/$J_ARCH/executable/size" ]; then M_EX_SIZE=$3; fi ;;
  metadata:root/files/*/sha256:string|receipt:root/sha256:string)
   json_hash "$3"
   if [ "$J_KIND" = receipt ] || [ "$1" = "root/files/$J_ARCH/sha256" ]; then M_SHA=$3; fi ;;
  metadata:root/files/*/size:number|receipt:root/size:number)
   json_size "$3"
   if [ "$J_KIND" = receipt ] || [ "$1" = "root/files/$J_ARCH/size" ]; then M_SIZE=$3; fi ;;
  metadata:root/runtime/smoke_mode:string) case "$3" in run|file) M_MODE=$3 ;; *) json_bad ;; esac ;;
  metadata:root/runtime/glibc_min:string) [ "$3" = 2.34 ] || json_bad; M_GLIBC=$3 ;;
  receipt:root/metadata_sha256:string) json_hash "$3"; M_META=$3 ;;
  receipt:root/license_sha256:string) json_hash "$3"; M_LEGAL=$3 ;;
  journal:root/old:string) [ -z "$3" ] || valid_gen "$3" || json_bad; M_OLD=$3 ;;
  journal:root/new:string) valid_gen "$3" || json_bad; M_NEW=$3 ;;
  journal:root/had_bin:number) case "$3" in 0|1) M_HAD=$3 ;; *) json_bad ;; esac ;;
  *) json_bad ;;
 esac
}
json_required() { case "$1" in *"|$2|"*) ;; *) json_bad ;; esac; }
json_object_end() {
 case "$J_KIND:$1" in
  metadata:root) for J_R in version status license_notices files runtime; do json_required "$2" "$J_R"; done ;;
  metadata:root/files) json_required "$2" "$J_ARCH" ;;
  metadata:root/files/*/executable) for J_R in path sha256 size; do json_required "$2" "$J_R"; done ;;
  metadata:root/files/*) for J_R in filename url sha256 size; do json_required "$2" "$J_R"; done ;;
  metadata:root/runtime) json_required "$2" smoke_mode; json_required "$2" glibc_min ;;
  receipt:root) for J_R in version architecture sha256 size metadata_sha256 license_sha256; do json_required "$2" "$J_R"; done ;;
  journal:root) for J_R in old new had_bin; do json_required "$2" "$J_R"; done ;;
 esac
}
json_object() {
 json_accept "$2" object ''
 set -- "$1" "$2" '|'
 json_next; json_space
 if [ "$J_BYTE" != 125 ]; then
  while :; do
   json_string
   case "$J_TEXT" in ''|*[!a-zA-Z0-9_-]*) json_bad ;; esac
   case "$3" in *"|$J_TEXT|"*) json_bad ;; esac
   set -- "$1" "$2" "$3$J_TEXT|" "$J_TEXT"
   json_space; [ "$J_BYTE" = 58 ] || json_bad; json_next
   json_value "$(( $1 + 1 ))" "$2/$4"
   json_space
   case "$J_BYTE" in 125) break ;; 44) json_next; json_space ;; *) json_bad ;; esac
  done
 fi
 json_object_end "$2" "$3"
 json_next
}
json_array() {
 json_accept "$2" array ''
 set -- "$1" "$2" 0
 json_next; json_space
 if [ "$J_BYTE" != 93 ]; then
  while :; do
   [ "$3" -lt 2 ] || json_bad
   json_value "$(( $1 + 1 ))" "$2/element"
   set -- "$1" "$2" "$(( $3 + 1 ))"
   json_space; case "$J_BYTE" in 93) break ;; 44) json_next; json_space ;; *) json_bad ;; esac
  done
 fi
 json_next
}
json_value() {
 [ "$1" -le 8 ] || json_bad
 json_space
 case "$J_BYTE" in
  123) json_object "$1" "$2" ;;
  91) json_array "$1" "$2" ;;
  34) json_string; json_accept "$2" string "$J_TEXT" ;;
  110) for J_EXPECT in 110 117 108 108; do [ "$J_BYTE" = "$J_EXPECT" ] || json_bad; json_next; done; json_accept "$2" null '' ;;
  45|4[89]|5[0-7])
   J_ENCODED=
   while :; do case "$J_BYTE" in 43|45|46|4[89]|5[0-7]|69|101) json_octet "$J_BYTE"; json_next ;; *) break ;; esac; done
   J_TEXT=$(printf '%b' "$J_ENCODED")
   json_match "$J_TEXT" '^-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?$'
   json_accept "$2" number "$J_TEXT" ;;
  *) json_bad ;;
 esac
}
json_document() (
 J_KIND=$1 J_ARCH=$2 J_LICENSE=$3
 M_SELECTED_URL= M_FORMAT= M_EX_SHA= M_EX_SIZE= M_FILENAME=
 M_VERSION= M_SHA= M_SIZE= M_MODE= M_GLIBC= M_URLS= M_META= M_LEGAL= M_OLD= M_NEW= M_HAD=
 M_FILES='|' M_ARCHES='|' M_NAMES='|' M_HAS_ARCHES=0 M_HAS_NAMES=0
 json_next; json_value 0 root; json_space; [ "$J_BYTE" = EOF ] || json_bad
 case "$J_KIND" in
  metadata)
   for J_A in linux-aarch64 linux-x86_64; do
    J_PRESENT=0; case "$M_FILES" in *"|$J_A|"*) J_PRESENT=1 ;; esac
    if [ "$M_HAS_ARCHES" = 1 ]; then J_LISTED=0; case "$M_ARCHES" in *"|$J_A|"*) J_LISTED=1 ;; esac; [ "$J_PRESENT" = "$J_LISTED" ] || json_bad; fi
    if [ "$M_HAS_NAMES" = 1 ]; then J_LISTED=0; case "$M_NAMES" in *"|$J_A|"*) J_LISTED=1 ;; esac; [ "$J_PRESENT" = "$J_LISTED" ] || json_bad; fi
   done
   for J_URL in $M_URLS; do [ "$J_URL" = "/$M_VERSION/${J_URL##*/}" ] || json_bad; done
   if [ "$M_FORMAT" = tar.gz ]; then
    [ "$M_FILENAME" = "$J_ARCH.tar.gz" ] && [ "$M_SELECTED_URL" = "/$M_VERSION/$J_ARCH.tar.gz" ] && [ -n "$M_EX_SHA" ] && [ -n "$M_EX_SIZE" ] || json_bad
    printf '%s %s %s %s %s %s %s %s\n' "$M_VERSION" "$M_SHA" "$M_SIZE" "$M_MODE" "$M_GLIBC" "$M_EX_SHA" "$M_EX_SIZE" "$M_FORMAT"
   else printf '%s %s %s %s %s\n' "$M_VERSION" "$M_SHA" "$M_SIZE" "$M_MODE" "$M_GLIBC"; fi ;;
  receipt) printf '%s %s %s %s %s\n' "$M_SHA" "$M_META" "$M_LEGAL" "$M_VERSION" "$M_SIZE" ;;
  journal) printf '%s %s %s\n' "${M_OLD:--}" "$M_NEW" "$M_HAD" ;;
 esac
)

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
 parsed=$(json_parse receipt "$STORE/$generation/receipt.json") || fail 'Invalid installation receipt.'
 read -r hash meta_hash legal_hash receipt_version receipt_size <<EOF_RECEIPT
$parsed
EOF_RECEIPT
 case "$generation" in "releases/$receipt_version."????????) ;; *) fail 'Receipt version/path mismatch.' ;; esac
 [ "$(stat -c %s "$STORE/$generation/mz")" = "$receipt_size" ] || fail 'Installed binary size mismatch.'
 printf '%s  %s\n' "$hash" "$STORE/$generation/mz" | sha256sum -c - >/dev/null || fail 'Installed binary integrity mismatch.'
 printf '%s  %s\n%s  %s\n' "$meta_hash" "$STORE/$generation/metadata.json" "$legal_hash" "$STORE/$generation/LICENSE" | sha256sum -c - >/dev/null || fail 'Modified release metadata or notices; nothing removed.'
}
atomic_link() { destination=$1; raw=$2; dir=${destination%/*}; scratch=$(mktemp -d "$dir/.mozhi-link.XXXXXXXX"); ln -s "$raw" "$scratch/link"; mv -Tf "$scratch/link" "$destination"; rmdir "$scratch"; }
recover_transaction() {
 [ -e "$STORE/.transaction.json" ] || return 0
 regular "$STORE/.transaction.json"
 [ "$(stat -c %s "$STORE/.transaction.json")" -le 4096 ] || fail 'Oversized recovery journal.'
 parsed=$(json_parse journal "$STORE/.transaction.json") || fail 'Invalid recovery journal.'
 read -r old new had_bin <<EOF_JOURNAL
$parsed
EOF_JOURNAL
 [ "$old" != - ] || old=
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
parsed=$(json_parse metadata "$TEMP/metadata.json" "$TEMP/LICENSE") || fail 'Invalid release metadata.'
read -r VERSION SHA SIZE MODE GLIBC_MIN EX_SHA EX_SIZE FORMAT <<EOF_METADATA
$parsed
EOF_METADATA
GLIBC=$(getconf GNU_LIBC_VERSION 2>/dev/null | sed -n 's/^glibc //p')
[ -n "$GLIBC" ] && [ "$(printf '%s\n%s\n' "$GLIBC_MIN" "$GLIBC" | sort -V | head -n 1)" = "$GLIBC_MIN" ] || fail 'GNU libc 2.34 or newer is required.'
[ "$FORMAT" = tar.gz ] || fail 'This release has no verified NxDB tar.gz archive yet; existing installation preserved.'
get "/$VERSION/$ARCH.tar.gz" "$TEMP/release.tar.gz" 16777216
[ "$(stat -c %s "$TEMP/release.tar.gz")" = "$SIZE" ] || fail 'Archive size mismatch.'
printf '%s  %s\n' "$SHA" "$TEMP/release.tar.gz" | sha256sum -c - >/dev/null || fail 'Archive SHA256 mismatch. Nothing extracted, executed or installed.'
# Output only the one canonical member to a new private file. Never extract
# archive paths, links, ownership, modes or scripts into the filesystem.
if ! (unset TAR_OPTIONS GZIP; ulimit -f 32768; timeout 30 tar -xzOf "$TEMP/release.tar.gz" -- "mozhi/$ARCH/bin/mz" > "$TEMP/mz"); then fail 'Archive extraction failed.'; fi
[ "$(stat -c %s "$TEMP/mz")" = "$EX_SIZE" ] || fail 'Executable size mismatch.'
printf '%s  %s\n' "$EX_SHA" "$TEMP/mz" | sha256sum -c - >/dev/null || fail 'Executable SHA256 mismatch. Nothing executed or installed.'
# Receipts continue to identify the installed executable, not compressed bytes.
SHA=$EX_SHA; SIZE=$EX_SIZE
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
cp "$TEMP/LICENSE" "$STAGE/LICENSE"
META_SHA=$(sha256sum "$STAGE/metadata.json" | cut -d ' ' -f 1)
LEGAL_SHA=$(sha256sum "$STAGE/LICENSE" | cut -d ' ' -f 1)
# Every interpolated field has been restricted to safe ASCII by the schema.
printf '{"version":"%s","architecture":"%s","sha256":"%s","size":%s,"metadata_sha256":"%s","license_sha256":"%s"}\n' "$VERSION" "$ARCH" "$SHA" "$SIZE" "$META_SHA" "$LEGAL_SHA" > "$STAGE/receipt.json"
printf '%s  %s\n' "$SHA" "$STAGE/mz" | sha256sum -c - >/dev/null || fail 'Installed candidate SHA256 mismatch.'
verify_runtime "$STAGE/mz"
NEW=releases/${STAGE##*/}
check_receipt "$NEW"
JOURNAL_TMP=$(mktemp "$STORE/.journal.XXXXXXXX")
[ -z "$OLD" ] || valid_gen "$OLD" || fail 'Invalid previous generation.'
valid_gen "$NEW" || fail 'Invalid candidate generation.'
printf '{"old":"%s","new":"%s","had_bin":%s}\n' "$OLD" "$NEW" "$HAD_BIN" > "$JOURNAL_TMP"
mv -Tf "$JOURNAL_TMP" "$STORE/.transaction.json"
owned_link
atomic_link "$STORE/current" "$NEW"
if [ "$HAD_BIN" = 0 ]; then [ ! -e "$LINK" ] && [ ! -L "$LINK" ] || fail 'Unrelated bin destination appeared; activation rolled back.'; ln -s "$TARGET" "$LINK"; fi
rm "$STORE/.transaction.json"; COMMITTED=1
printf 'Installed verified Mozhi %s (%s) at %s\nPrevious releases and other installations were preserved.\n' "$VERSION" "$ARCH" "$LINK"
printf 'For this terminal: export PATH="$HOME/.local/bin:$PATH"; hash -r\n'
