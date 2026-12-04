#!/bin/sh
# Mozhi official installer. This is the only public shell installer.
# Downloads data and a SHA256-verified native executable, never another script.
# 0.3.2 flow: resilient downloads (retry + pinned CDN fallback), colored
# animated output on terminals, Linux distro/libc detection with musl smoke
# gating, macOS/Windows guidance, optional npm CLI setup and optional .deb
# system packaging from the verified runtime archive.
set -eu
umask 077
LC_ALL=C; export LC_ALL
BASE=https://cbmozhi.netlify.app
OWNER=mozhi-official-distribution-v1

# ---- Flags (curl | sh passes none; use: curl ... | sh -s -- --deb) ----
DO_DEB=0
DO_NPM=0
for ARG in "$@"; do
 case "$ARG" in
  --deb) DO_DEB=1 ;;
  --npm) DO_NPM=1 ;;
  --help|-h) DO_HELP=1 ;;
  *) printf '%s\n' "Mozhi: unknown option '$ARG' (try --help)" >&2; exit 1 ;;
 esac
done

# ---- Color + animation layer (stderr only; honors NO_COLOR / pipes) ----
if [ -t 2 ] && [ -z "${NO_COLOR:-}" ]; then
 ESC=$(printf '\033')
 C_RESET="${ESC}[0m" C_BOLD="${ESC}[1m" C_GREEN="${ESC}[32m"
 C_RED="${ESC}[31m" C_YELLOW="${ESC}[33m" C_CYAN="${ESC}[36m" C_DIM="${ESC}[2m"
 ANIMATE=1
else
 C_RESET= C_BOLD= C_GREEN= C_RED= C_YELLOW= C_CYAN= C_DIM=
 ANIMATE=0
fi
info() { printf '%s\n' "${C_CYAN}  »${C_RESET} $*" >&2; }
step()  { printf '%s\n' "${C_BOLD}${C_CYAN}  ▶ ${C_RESET}$*" >&2; }
ok()    { printf '%s\n' "${C_GREEN}  ✔${C_RESET} $*" >&2; }
warn()  { printf '%s\n' "${C_YELLOW}  !${C_RESET} $*" >&2; }
die()   { printf '%s\n' "${C_RED}  ✘ Mozhi: $*${C_RESET}" >&2; exit 1; }
[ "${DO_HELP:-0}" = 1 ] && {
cat >&2 <<EOT
${C_BOLD}Mozhi installer${C_RESET} — official one-line setup.
  ${C_DIM}curl -fsSL https://cbmozhi.netlify.app/install.sh | sh${C_RESET}
Options (pipe arguments with: curl -fsSL URL | sh -s -- <option>):
  --deb    Also build a .deb from the verified runtime archive for
           Debian/Ubuntu system installation (needs dpkg-deb; installs
           only when running as root, otherwise prints the command).
  --npm    Additionally install the npm 3.10 full-language CLI
           (requires Node.js 22+; on macOS this is the primary path).
  --help   Show this text.
Platforms: Linux x86_64/ARM64 (Ubuntu, Debian, Fedora, Arch, Alpine,
and other distributions) install the native 3.12 runtime. macOS and
Windows receive guided setup for the supported CLI paths.
${C_RESET}
EOT
exit 0; }

SPIN_PID= CPID= SPIN_STEP=1
if sleep 0.1 2>/dev/null; then SPIN_STEP=0.1; fi
spin_start() {
 [ "$ANIMATE" = 1 ] || return 0
 SPIN_MSG=$*
 ( i=0
   while :; do
    i=$(( (i + 1) % 4 )); case $i in 0) F='|' ;; 1) F='/' ;; 2) F='-' ;; 3) F='\'; esac
    printf '\r\033[2K%s%s %s%s' "${C_CYAN}${F}${C_RESET}" "${C_DIM}" "$SPIN_MSG" "${C_RESET}" >&2
    sleep "$SPIN_STEP" 2>/dev/null || sleep 1
   done ) &
 SPIN_PID=$!
}
spin_stop() {
 [ -n "$SPIN_PID" ] || return 0
 kill "$SPIN_PID" 2>/dev/null || true
 wait "$SPIN_PID" 2>/dev/null || true
 SPIN_PID=
 printf '\r\033[2K' >&2
}
bar_draw() { # bar_draw <cur> <total>
 B_W=22
 B_F=$(( $1 * B_W / $2 )); [ "$B_F" -le "$B_W" ] || B_F=$B_W
 [ "$B_F" -ge 0 ] || B_F=0
 PCT=$(( $1 * 100 / $2 )); [ "$PCT" -le 100 ] || PCT=100
 B_BAR=; B_I=0
 while [ "$B_I" -lt "$B_F" ]; do B_BAR="$B_BAR#"; B_I=$(( B_I + 1 )); done
 while [ "$B_I" -lt "$B_W" ]; do B_BAR="$B_BAR-"; B_I=$(( B_I + 1 )); done
 printf '\r\033[2K  %s[%s] %s%%  %sKiB%s' "${C_GREEN}" "$B_BAR" "$PCT" "$(( $1 / 1024 ))" "${C_RESET}" >&2
}
# fetch <path-or-url> <dest> <max-bytes> [expected-size] — retries, animated.
fetch() {
 url=$1; dest=$2; maxsz=$3; total=${4:-}
 attempt=1; rc=1
 errf=$(mktemp "${TMPDIR:-/tmp}/mozhi-curl.XXXXXXXX") || errf=/tmp/mozhi-curl.$$
 while [ "$attempt" -le 4 ]; do
  if [ "$ANIMATE" = 1 ] && [ -n "$total" ]; then
   curl -q --proto '=https' --tlsv1.2 --fail --silent --show-error --connect-timeout 15 --max-time 120 --max-filesize "$maxsz" "$url" -o "$dest" 2>"$errf" &
   CPID=$!
   while kill -0 "$CPID" 2>/dev/null; do
    cur=$(stat -c %s "$dest" 2>/dev/null || printf '0')
    bar_draw "$cur" "$total"
    sleep "$SPIN_STEP" 2>/dev/null || sleep 1
   done
   wait "$CPID" 2>/dev/null && rc=0 || rc=$?
   CPID=
   printf '\r\033[2K' >&2
  else
   [ "$ANIMATE" = 1 ] && spin_start "Downloading ${url##*/} (attempt $attempt/4)"
   if curl -q --proto '=https' --tlsv1.2 --fail --silent --show-error --connect-timeout 15 --max-time 120 --max-filesize "$maxsz" "$url" -o "$dest" 2>"$errf"; then rc=0; else rc=$?; fi
   spin_stop
  fi
  if [ "$rc" = 0 ]; then rm -f "$errf"; return 0; fi
  if [ "$attempt" -ge 4 ]; then
   [ -s "$errf" ] && sed 's/^/    /' "$errf" >&2
   rm -f "$errf"
   return "$rc"
  fi
  warn "download error ($rc) for ${url##*/}; retrying (attempt ${attempt}/4)"
  attempt=$(( attempt + 1 ))
  sleep 1
 done
 rm -f "$errf"
 return "$rc"
}

# ---- Platform gate (before prerequisite checks so every OS gets help) ----
UNAME_S=$(uname -s)
case "$UNAME_S" in
 Linux) ;;
 Darwin)
  step 'macOS detected'
  info "The native 3.12 runtime is published for Linux today; macOS is not a native target yet."
  if [ "$DO_NPM" = 1 ]; then
   if command -v npm >/dev/null 2>&1; then
    info 'Installing the npm 3.10 full-language CLI (pinned)...'
    npm install -g @crossberryweb/mozhi@3.10.0 >/dev/null 2>&1 || die 'npm installation failed; install Node.js 22+ first'
    ok 'npm CLI installed. Check: mz --version'
   else
    die 'Node.js 22+ (npm) is required on macOS. Install it from nodejs.org and re-run with --npm.'
   fi
  else
   info 'Supported today: the npm CLI (Node.js 22+): npm install -g @crossberryweb/mozhi@3.10.0'
   info 'Re-run with --npm to let this installer run that for you.'
   info 'Native Linux runtime paths: use a Linux machine or container.'
  fi
  exit 2 ;;
 MINGW*|MSYS*|CYGWIN*|Windows*)
  step 'Windows detected'
  info "The native 3.12 runtime requires a Linux kernel; Windows has no native target yet."
  info 'Path 1 (native runtime): install WSL, then run this one-liner inside Ubuntu.'
  info "  ${C_BOLD}wsl --install -d Ubuntu${C_RESET}"
  info 'Path 2 (full-language CLI, PowerShell): npm install -g @crossberryweb/mozhi@3.10.0'
  exit 2 ;;
 *) die "Unsupported operating system: $UNAME_S" ;;
esac

fail() { printf '%s\n' "Mozhi: $*" >&2; exit 1; }
for cmd in curl sha256sum od tr sed timeout getconf sort stat readlink mktemp flock cp mv grep find wc head cut ls cat ln id chmod rm uname mkdir rmdir tar sleep; do command -v "$cmd" >/dev/null 2>&1 || fail "Required command missing: $cmd"; done
case "$(uname -m)" in x86_64|amd64) ARCH=linux-x86_64; MACHINE=3e00 ;; aarch64|arm64) ARCH=linux-aarch64; MACHINE=b700 ;; *) fail 'Only ARM64 and x86_64 are supported.' ;; esac
DISTRO= DISTRO_PRETTY=
if [ -r /etc/os-release ]; then
 DISTRO=$(sed -n 's/^ID=//p' /etc/os-release | head -n 1 | tr -d '"')
 DISTRO_PRETTY=$(sed -n 's/^PRETTY_NAME=//p' /etc/os-release | head -n 1 | tr -d '"')
fi
GLIBC=$(getconf GNU_LIBC_VERSION 2>/dev/null | sed -n 's/^glibc //p')
MUSL=0
if [ -n "$GLIBC" ]; then
 [ "$(printf '%s\n%s\n' 2.34 "$GLIBC" | sort -V | head -n 1)" = 2.34 ] || fail "GNU libc 2.34 or newer is required (found $GLIBC)."
elif ldd --version 2>/dev/null | head -n 1 | grep -q musl || ls /lib/ld-musl-*.so.1 >/dev/null 2>&1; then
 MUSL=1
else
 fail 'GNU libc 2.34+ or musl is required; no supported C library was detected.'
fi
step "Mozhi native runtime setup — ${ARCH}"
[ -n "$DISTRO_PRETTY" ] && info "Distribution: $DISTRO_PRETTY"
if [ "$MUSL" = 1 ]; then
 warn 'musl libc detected: the pinned static runtime must pass its execution smoke test before activation.'
fi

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
   case "$3" in linux-aarch64.bin|linux-x86_64.bin) ;; *) json_bad ;; esac
   J_A=${3%.bin}; case "$M_NAMES" in *"|$J_A|"*) json_bad ;; esac; M_NAMES="$M_NAMES$J_A|" ;;
  metadata:root/files/*/filename:string)
   J_A=${1#root/files/}; J_A=${J_A%%/*}; [ "$3" = "$J_A.bin" ] || json_bad ;;
  metadata:root/files/*/url:string)
   J_A=${1#root/files/}; J_A=${J_A%%/*}
   json_match "$3" "^/(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})/$J_A\\.bin$"
   M_URLS="$M_URLS $3" ;;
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
   printf '%s %s %s %s %s\n' "$M_VERSION" "$M_SHA" "$M_SIZE" "$M_MODE" "$M_GLIBC" ;;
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
TEMP= STAGE= JOURNAL_TMP= LOCKED=0 COMMITTED=0 FALLBACK_ARCHIVE= SOURCE_LABEL=
cleanup() {
 result=$?; trap - EXIT INT TERM
 spin_stop
 [ -z "$CPID" ] || { kill "$CPID" 2>/dev/null || true; wait "$CPID" 2>/dev/null || true; }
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
step 'Resolving the published release'
SOURCE_LABEL=cloud
if fetch "$BASE/api/releases/latest" "$TEMP/metadata.json" 98304; then
 SOURCE_LABEL=cloud
else
 warn 'Distribution API unavailable; falling back to the pinned CDN metadata.'
 fetch "$BASE/install/metadata.json" "$TEMP/metadata.json" 98304 || fail 'Release metadata unavailable from both the API and the pinned CDN.'
 SOURCE_LABEL=cdn
fi
parsed=$(json_parse metadata "$TEMP/metadata.json" "$TEMP/LICENSE") || fail 'Invalid release metadata.'
read -r VERSION SHA SIZE MODE GLIBC_MIN <<EOF_METADATA
$parsed
EOF_METADATA
if [ "$MUSL" = 0 ] && [ -n "$GLIBC" ]; then
 [ "$(printf '%s\n%s\n' "$GLIBC_MIN" "$GLIBC" | sort -V | head -n 1)" = "$GLIBC_MIN" ] || fail "This release requires GNU libc $GLIBC_MIN or newer (found $GLIBC)."
fi
ok "Release $VERSION resolved (${SOURCE_LABEL})."
step 'Downloading the verified runtime'
if fetch "$BASE/$VERSION/$ARCH.bin" "$TEMP/mz" 16777216 "$SIZE"; then
 SOURCE_BIN=api
else
 warn 'Runtime download from the API failed; falling back to the pinned CDN runtime archive.'
 fetch "$BASE/install/mozhi-$VERSION-$ARCH.tar.gz" "$TEMP/runtime.tar.gz" 16777216 || fail 'Runtime unavailable from both the API and the pinned CDN.'
 tar -xOf "$TEMP/runtime.tar.gz" "mozhi/$ARCH/bin/mz" > "$TEMP/mz" || fail 'Pinned runtime archive is unreadable.'
 FALLBACK_ARCHIVE=$TEMP/runtime.tar.gz
 SOURCE_BIN=cdn-archive
fi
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
step 'Verifying the runtime (version + smoke test)'
verify_runtime "$TEMP/mz"
ok 'Runtime verified before anything is installed.'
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
ok "Installed verified Mozhi $VERSION ($ARCH) at $LINK"
info "Source: $SOURCE_LABEL runtime (${SOURCE_BIN}); previous releases were preserved."
printf '%s\n' "${C_BOLD}For this terminal: export PATH=\"\$HOME/.local/bin:\$PATH\"; hash -r${C_RESET}" >&2
# ---- Optional .deb system packaging from the verified runtime archive ----
if [ "$DO_DEB" = 1 ]; then
 step 'Building the .deb system package'
 if ! command -v dpkg-deb >/dev/null 2>&1; then
  warn 'dpkg-deb not found: .deb packaging applies to Debian/Ubuntu systems; skipped.'
 else
  if [ -z "$FALLBACK_ARCHIVE" ]; then
   fetch "$BASE/install/mozhi-$VERSION-$ARCH.tar.gz" "$TEMP/runtime.tar.gz" 16777216 || fail 'Runtime archive download failed; .deb packaging aborted.'
   FALLBACK_ARCHIVE=$TEMP/runtime.tar.gz
  fi
  tar -xOf "$FALLBACK_ARCHIVE" "mozhi/$ARCH/bin/mz" > "$TEMP/deb-mz" || fail 'Archive unreadable for .deb packaging.'
  [ "$(sha256sum "$TEMP/deb-mz" | cut -d ' ' -f 1)" = "$SHA" ] || fail 'Archive binary does not match the verified installation; .deb aborted.'
  case "$ARCH" in linux-x86_64) DEBARCH=amd64 ;; linux-aarch64) DEBARCH=arm64 ;; esac
  DEB_STAGE=$(mktemp -d "$STORE/deb.XXXXXXXX")
  chmod 0755 "$DEB_STAGE"
  mkdir -p "$DEB_STAGE/DEBIAN" "$DEB_STAGE/usr/local/bin" "$DEB_STAGE/usr/share/doc/mozhi/docs"
  chmod 0755 "$DEB_STAGE/DEBIAN" "$DEB_STAGE/usr/local/bin" "$DEB_STAGE/usr" "$DEB_STAGE/usr/local" "$DEB_STAGE/usr/share" "$DEB_STAGE/usr/share/doc" "$DEB_STAGE/usr/share/doc/mozhi" "$DEB_STAGE/usr/share/doc/mozhi/docs" 2>/dev/null || true
  chmod 0644 "$DEB_STAGE/DEBIAN/control" 2>/dev/null || true
  cp "$TEMP/deb-mz" "$DEB_STAGE/usr/local/bin/mz"
  chmod 0755 "$DEB_STAGE/usr/local/bin/mz"
  tar -xOf "$FALLBACK_ARCHIVE" mozhi/common/LICENSE > "$DEB_STAGE/usr/share/doc/mozhi/LICENSE" 2>/dev/null || cp "$TEMP/LICENSE" "$DEB_STAGE/usr/share/doc/mozhi/LICENSE"
  tar -xOf "$FALLBACK_ARCHIVE" mozhi/common/README.md > "$DEB_STAGE/usr/share/doc/mozhi/README.md" 2>/dev/null || true
  tar -xOf "$FALLBACK_ARCHIVE" mozhi/common/docs/universal.md > "$DEB_STAGE/usr/share/doc/mozhi/docs/universal.md" 2>/dev/null || true
  KIB=$(( $(stat -c %s "$TEMP/deb-mz") / 1024 + 1 ))
  {
   printf 'Package: mozhi\n'
   printf 'Version: %s\n' "$VERSION"
   printf 'Architecture: %s\n' "$DEBARCH"
   printf 'Maintainer: Mozhi Official Distribution <noreply@cbmozhi.netlify.app>\n'
   printf 'Installed-Size: %s\n' "$KIB"
   printf 'Section: devel\n'
   printf 'Priority: optional\n'
   printf 'Homepage: %s\n' "$BASE"
   printf 'Description: Mozhi experimental native runtime (scalar/package-core)\n'
   printf ' Closed-source proprietary runtime pinned to the verified 3.12.0 bytes.\n'
   printf ' Terms and third-party notices: /usr/share/doc/mozhi/LICENSE\n'
  } > "$DEB_STAGE/DEBIAN/control"
  DEB_PATH="$STORE/mozhi_${VERSION}_${DEBARCH}.deb"
  dpkg-deb --build --root-owner-group "$DEB_STAGE" "$DEB_PATH" >/dev/null || fail 'dpkg-deb build failed.'
  rm -rf "$DEB_STAGE"
  ok "Built $DEB_PATH (installs /usr/local/bin/mz)."
  if [ "$UID_NOW" = 0 ]; then
   dpkg -i "$DEB_PATH" || warn 'dpkg -i reported an error; inspect the output above.'
  else
   info 'System install (overrides the user-local mz while active):'
   printf '%s\n' "${C_BOLD}  sudo dpkg -i \"$DEB_PATH\"${C_RESET}" >&2
   info "The user-local runtime at $LINK remains installed and unaffected."
  fi
 fi
fi
# ---- Optional npm full-language CLI (3.10) alongside the native runtime ----
if [ "$DO_NPM" = 1 ]; then
 if command -v npm >/dev/null 2>&1; then
  step 'Installing the npm 3.10 full-language CLI (pinned)'
  npm install -g @crossberryweb/mozhi@3.10.0 || warn 'npm installation failed; check Node.js 22+ and npm permissions.'
  ok 'npm CLI available as mozhi/mz from npm 3.10.0.'
 else
  warn 'npm not found: install Node.js 22+ to use the full-language CLI.'
 fi
fi
printf '%s\n' "${C_GREEN}${C_BOLD}  ✔ Mozhi setup complete${C_RESET}" >&2
