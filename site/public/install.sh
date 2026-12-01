#!/bin/sh
# Official Mozhi website installer. No sudo, remote shell execution or URL overrides.
# The approved artifact is the published @crossberryweb/mozhi 3.10.0 interpreter.
# Original distribution terms are retained; website ownership does not replace them.
set -eu
umask 077
# Ignore archive-option injection; curl also ignores per-user configuration.
unset TAR_OPTIONS

VERSION=3.10.0
ARCHIVE_URL='https://registry.npmjs.org/@crossberryweb/mozhi/-/mozhi-3.10.0.tgz'
ARCHIVE_SHA256=5d445c1e43b73d59bda1e2ae9bf64fda7fe2831f0e483615709b10eeeca8f262
ARCHIVE_SIZE=8097555
LICENSE_SHA256=8015faa96f4668fcaeb70be04f853fab71999b804f6c7edb0ae5d859b03d7216
OWNER=mozhi-website-installer-v1
BEGIN='# >>> Mozhi website installer PATH >>>'
END='# <<< Mozhi website installer PATH <<<'
ACTION=${1:-install}
[ "$#" -eq 0 ] || shift
MODIFY_PATH=1
for arg in "$@"; do
    case "$arg" in
        --no-modify-path) MODIFY_PATH=0 ;;
        *) printf 'Mozhi: unknown option: %s\n' "$arg" >&2; exit 1 ;;
    esac
done
fail() { printf 'Mozhi: %s\n' "$*" >&2; exit 1; }
say() { printf '%s\n' "$*"; }
case "$ACTION" in
    help|--help|-h)
        say 'Usage: sh install.sh [install|update|uninstall|status] [--no-modify-path]'
        say 'Installs the approved Mozhi 3.10.0 interpreter to ~/.local/bin/mz.'
        say 'update reinstalls the latest release approved in this installer (currently 3.10.0).'
        say 'No npm launcher commands, privilege escalation or unrelated-file overwrites.'
        exit 0 ;;
    install|update|uninstall|status) ;;
    *) fail 'Expected install, update, uninstall, status or help.' ;;
esac
[ "$(uname -s)" = Linux ] || fail 'Unsupported operating system. Use Linux (Ubuntu/Debian), not macOS, Windows or native Android.'
case "$(uname -m)" in
    x86_64|amd64)
        ARCH=x86_64
        BIN_SHA256=caf0da617fb956f761457bb847a120197f648253e51c51e735d3191dc256b6ca
        BIN_SIZE=13637272
        MACHINE=3e00 ;;
    aarch64|arm64)
        ARCH=arm64
        BIN_SHA256=8ea049fb90cf8d7f02e8a17427830c1639262e4c7a7607aa27cb6a4c1505945b
        BIN_SIZE=14309192
        MACHINE=b700 ;;
    *) fail 'Unsupported CPU. This installer supports Linux x86_64 and ARM64 only.' ;;
esac
[ -z "${ANDROID_ROOT:-}" ] && [ -z "${ANDROID_DATA:-}" ] || fail 'Native Android/Termux is not validated. Run inside proot-distro Debian/Ubuntu; see /install/#android.'
for tool in sha256sum stat id readlink mktemp chmod mkdir mv rm ln cat grep awk wc od tr rmdir; do
    command -v "$tool" >/dev/null 2>&1 || fail "Required tool missing: $tool (install coreutils/util-linux)."
done
case "${HOME:-}" in
    /*) ;;
    *) fail 'HOME must be an absolute, existing user directory.' ;;
esac
case "$HOME" in
    /|*/../*|*/./*|*/..|*/.|*'
'*|*'
'*) fail 'Unsafe HOME path.' ;;
esac
[ -d "$HOME" ] && [ ! -L "$HOME" ] || fail 'HOME must be a real directory, not a symlink.'
UID_NOW=$(id -u)
# Reject symlinked ancestors. Do not follow a redirected user bin/store/profile.
plain_path() {
    part=$1
    while [ "$part" != / ]; do
        [ ! -L "$part" ] || fail "Refusing symlinked path: $part"
        part=${part%/*}; [ -n "$part" ] || part=/
    done
}
private_dir() {
    plain_path "$1"
    if [ ! -e "$1" ]; then mkdir "$1" || fail "Cannot create directory: $1"; fi
    [ -d "$1" ] && [ "$(stat -c %u "$1")" = "$UID_NOW" ] || fail "Directory is not owned by you: $1"
    mode=$(stat -c %a "$1")
    case "$mode" in *[2367][0-7]|*[0-7][2367]) fail "Directory is writable by another user/group: $1" ;; esac
}
plain_path "$HOME"
[ "$(stat -c %u "$HOME")" = "$UID_NOW" ] || fail 'HOME is not owned by the current user.'
mode=$(stat -c %a "$HOME")
case "$mode" in *[2367][0-7]|*[0-7][2367]) fail 'HOME must not be writable by other users/groups.' ;; esac
BIN_DIR=$HOME/.local/bin
STORE=$HOME/.local/share/mozhi-website
LINK=$BIN_DIR/mz
EXPECTED_LINK=$STORE/current/mz

if [ "$ACTION" = status ] && [ ! -e "$STORE" ] && [ ! -L "$STORE" ]; then
    say "Mozhi is not managed by this installer (Linux $ARCH)."; exit 1
fi
if [ "$ACTION" = uninstall ] && [ ! -e "$STORE" ] && [ ! -L "$STORE" ]; then
    [ ! -e "$LINK" ] && [ ! -L "$LINK" ] || fail 'mz exists but is not owned by this installer; nothing removed.'
    say 'No managed Mozhi installation found; nothing removed.'; exit 0
fi
private_dir "$HOME/.local"
private_dir "$BIN_DIR"
private_dir "$HOME/.local/share"
private_dir "$STORE"
if [ -e "$STORE/.owner" ] || [ -L "$STORE/.owner" ]; then
    [ -f "$STORE/.owner" ] && [ ! -L "$STORE/.owner" ] && [ "$(cat "$STORE/.owner")" = "$OWNER" ] || fail 'Unrecognized installer store; nothing modified.'
else
    # Never adopt existing data, including hidden files.
    for existing in "$STORE"/* "$STORE"/.[!.]* "$STORE"/..?*; do
        [ ! -e "$existing" ] && [ ! -L "$existing" ] || fail 'Nonempty unowned installer store; nothing modified.'
    done
    printf '%s\n' "$OWNER" > "$STORE/.owner"
fi
mkdir "$STORE/.lock" 2>/dev/null || fail 'Installer locked. Another process may be running; inspect an interrupted .lock before retrying.'
STAGE=
ACTIVATED=0
CREATED_LINK=0
COMMITTED=0
MARKERS_OWNED=0
OLD_CURRENT=
cleanup() {
    result=$?
    trap - EXIT HUP INT TERM
    if [ "$ACTIVATED" = 1 ] && [ "$COMMITTED" = 0 ]; then
        if [ -n "$OLD_CURRENT" ]; then
            ln -s "$OLD_CURRENT" "$STORE/.restore" && mv -Tf "$STORE/.restore" "$STORE/current" || say 'WARNING: automatic rollback failed; inspect the installer store.' >&2
        else
            rm -f "$STORE/current"
        fi
    fi
    if [ "$CREATED_LINK" = 1 ] && [ "$COMMITTED" = 0 ]; then rm -f "$LINK"; fi
    [ -z "$STAGE" ] || rm -rf "$STAGE"
    if [ "$MARKERS_OWNED" = 1 ]; then rm -f "$STORE/.next" "$STORE/.restore"; fi
    rmdir "$STORE/.lock" 2>/dev/null || :
    exit "$result"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP
private_dir "$STORE/releases"
[ ! -e "$STORE/.next" ] && [ ! -L "$STORE/.next" ] || fail 'Interrupted activation marker exists; inspect the store.'
[ ! -e "$STORE/.restore" ] && [ ! -L "$STORE/.restore" ] || fail 'Interrupted rollback marker exists; inspect the store.'
MARKERS_OWNED=1

checksum() { [ "$(sha256sum "$1" | awk '{print $1}')" = "$2" ]; }
check_release() {
    name=$1
    case "$name" in 3.10.0.????????) ;; *) fail 'Unknown release directory; refusing to continue.' ;; esac
    case "$name" in *[!A-Za-z0-9._-]*) fail 'Unsafe release directory.' ;; esac
    dir=$STORE/releases/$name
    private_dir "$dir"
    [ -d "$dir" ] && [ "$(stat -c %u "$dir")" = "$UID_NOW" ] || fail 'Unowned release directory.'
    for f in mz LICENSE receipt; do
        [ -f "$dir/$f" ] && [ ! -L "$dir/$f" ] || fail 'Release file missing or redirected.'
        [ "$(stat -c %u "$dir/$f")" = "$UID_NOW" ] && [ "$(stat -c %h "$dir/$f")" = 1 ] || fail 'Unsafe release file ownership or hardlink.'
        file_mode=$(stat -c %a "$dir/$f")
        case "$file_mode" in *[2367][0-7]|*[0-7][2367]) fail 'Release file is writable by another user/group.' ;; esac
    done
    receipt=$(printf '%s\n%s\n%s\n%s\n' "$OWNER" "$VERSION" "$ARCH" "$BIN_SHA256")
    [ "$(cat "$dir/receipt")" = "$receipt" ] || fail 'Receipt mismatch; refusing to overwrite or remove this release.'
    checksum "$dir/mz" "$BIN_SHA256" && checksum "$dir/LICENSE" "$LICENSE_SHA256" || fail 'Installed files were modified; refusing to overwrite or remove them.'
    for f in "$dir"/* "$dir"/.[!.]* "$dir"/..?*; do
        [ -e "$f" ] || [ -L "$f" ] || continue
        case "$f" in "$dir/mz"|"$dir/LICENSE"|"$dir/receipt") ;; *) fail 'Unexpected file in managed release; nothing removed.' ;; esac
    done
}
if [ -e "$LINK" ] || [ -L "$LINK" ]; then
    [ -L "$LINK" ] && [ "$(readlink "$LINK")" = "$EXPECTED_LINK" ] || fail 'An unrelated mz already exists in ~/.local/bin; move it yourself before installing.'
fi
if [ -e "$STORE/current" ] || [ -L "$STORE/current" ]; then
    [ -L "$STORE/current" ] || fail 'Unexpected current path; not a managed symlink.'
    OLD_CURRENT=$(readlink "$STORE/current")
    case "$OLD_CURRENT" in releases/*) ;; *) fail 'Unsafe current release link.' ;; esac
    check_release "${OLD_CURRENT#releases/}"
fi
if [ "$ACTION" = update ] || [ "$ACTION" = status ]; then
    [ -n "$OLD_CURRENT" ] && [ -L "$LINK" ] || fail 'No complete managed installation. Use install first.'
fi

# Exact bounded profile blocks are the only shell configuration we change.
path_block() {
    printf '%s\n' "$BEGIN" 'case ":$PATH:" in' '  *":$HOME/.local/bin:"*) ;;' '  *) export PATH="$HOME/.local/bin:$PATH" ;;' 'esac' "$END"
}
check_profile() {
    plain_path "$1"
    if [ -e "$1" ]; then
        [ -f "$1" ] && [ "$(stat -c %u "$1")" = "$UID_NOW" ] || fail "Unsafe shell profile: $1"
        [ "$(stat -c %h "$1")" = 1 ] || fail "Refusing hardlinked shell profile: $1"
        profile_mode=$(stat -c %a "$1")
        case "$profile_mode" in *[2367][0-7]|*[0-7][2367]) fail "Shell profile is writable by another user/group: $1" ;; esac
        # An exact block can be removed; an edited/partial marker fails closed.
        if grep -F -q "$BEGIN" "$1" || grep -F -q "$END" "$1"; then
            block=$(awk -v b="$BEGIN" -v e="$END" '$0==b {inside=1} inside {print} $0==e {inside=0}' "$1")
            [ "$block" = "$(path_block)" ] || fail "Modified or duplicate PATH block in $1; inspect manually."
        fi
    fi
}
if [ "$ACTION" = uninstall ] || { [ "$ACTION" != status ] && [ "$MODIFY_PATH" = 1 ]; }; then
    for profile in "$HOME/.profile" "$HOME/.bash_profile" "$HOME/.bash_login" "$HOME/.bashrc" "$HOME/.zprofile" "$HOME/.zshrc"; do check_profile "$profile"; done
fi

if [ "$ACTION" = status ]; then
    say "Managed Mozhi $VERSION interpreter (Linux $ARCH)."
    say "Executable: $LINK"
    "$LINK" --version || fail 'The managed executable cannot run on this system.'
    COMMITTED=1; exit 0
fi
if [ "$ACTION" = uninstall ]; then
    # Validate everything before removing anything; keep ownership/lock metadata.
    for dir in "$STORE/releases"/* "$STORE/releases"/.[!.]* "$STORE/releases"/..?*; do
        [ -e "$dir" ] || [ -L "$dir" ] || continue
        check_release "${dir##*/}"
    done
    for profile in "$HOME/.profile" "$HOME/.bash_profile" "$HOME/.bash_login" "$HOME/.bashrc" "$HOME/.zprofile" "$HOME/.zshrc"; do
        if [ -f "$profile" ] && grep -F -q "$BEGIN" "$profile"; then
            tmp=$(mktemp "$HOME/.mozhi-profile.XXXXXXXX")
            awk -v b="$BEGIN" -v e="$END" '$0==b {inside=1; next} $0==e {inside=0; next} !inside {print}' "$profile" > "$tmp"
            chmod --reference="$profile" "$tmp"
            mv -f "$tmp" "$profile"
        fi
    done
    [ ! -L "$LINK" ] || rm "$LINK"
    rm -f "$STORE/current"
    for dir in "$STORE/releases"/*; do [ ! -d "$dir" ] || rm -rf "$dir"; done
    say 'Mozhi uninstalled. Unrelated files and shell settings were preserved.'
    say 'Installer ownership/lock directories are retained to avoid unsafe store adoption.'
    COMMITTED=1; exit 0
fi

for tool in curl tar; do command -v "$tool" >/dev/null 2>&1 || fail "Required tool missing: $tool. Install ca-certificates, curl, tar and gzip."; done
STAGE=$(mktemp -d "$STORE/releases/$VERSION.XXXXXXXX")
say "Downloading the official Mozhi $VERSION interpreter for Linux $ARCH..."
curl -q --proto '=https' --proto-redir '=https' --tlsv1.2 --fail --silent --show-error \
    --connect-timeout 20 --max-time 180 --max-redirs 0 --max-filesize 16777216 \
    --output "$STAGE/release.tgz" "$ARCHIVE_URL" || fail 'Official release download failed. Existing installation was not changed.'
[ "$(wc -c < "$STAGE/release.tgz" | tr -d ' ')" = "$ARCHIVE_SIZE" ] || fail 'Release download size mismatch.'
checksum "$STAGE/release.tgz" "$ARCHIVE_SHA256" || fail 'Release SHA256 mismatch. Nothing from the download was executed.'
# Read only fixed member names, after whole-archive verification. Never unpack paths.
tar -xOzf "$STAGE/release.tgz" "package/bin/mozhi-linux-$ARCH" > "$STAGE/mz" || fail 'Cannot read the official executable from the verified archive.'
tar -xOzf "$STAGE/release.tgz" package/LICENSE > "$STAGE/LICENSE" || fail 'Cannot read original release terms.'
[ "$(wc -c < "$STAGE/mz" | tr -d ' ')" = "$BIN_SIZE" ] && checksum "$STAGE/mz" "$BIN_SHA256" || fail 'Executable SHA256/size mismatch.'
checksum "$STAGE/LICENSE" "$LICENSE_SHA256" || fail 'Original release terms checksum mismatch.'
magic=$(od -An -tx1 -N6 "$STAGE/mz" | tr -d ' \n')
machine=$(od -An -tx1 -j18 -N2 "$STAGE/mz" | tr -d ' \n')
[ "$magic" = 7f454c460201 ] && [ "$machine" = "$MACHINE" ] || fail 'Release is not the expected ELF64 Linux architecture.'
chmod 755 "$STAGE/mz"
actual=$(MOZHI_NO_AI=1 "$STAGE/mz" --version) || fail 'Verified binary cannot run here. Check Linux architecture, loader and execution permissions (Android requires a supported Linux environment).'
[ "$actual" = "Mozhi $VERSION" ] || fail 'Verified binary reports an unexpected version.'
printf 'echo("Mozhi installation verified")\n' > "$STAGE/check.mz"
output=$(MOZHI_NO_AI=1 "$STAGE/mz" "$STAGE/check.mz") || fail 'Verified binary failed the language smoke check.'
[ "$output" = 'Mozhi installation verified' ] || fail 'Unexpected smoke-check output.'
rm "$STAGE/release.tgz" "$STAGE/check.mz"
printf '%s\n%s\n%s\n%s\n' "$OWNER" "$VERSION" "$ARCH" "$BIN_SHA256" > "$STAGE/receipt"
name=${STAGE##*/}
# Check unowned links again after the download; activation never replaces a foreign file.
if [ -e "$LINK" ] || [ -L "$LINK" ]; then
    [ -L "$LINK" ] && [ "$(readlink "$LINK")" = "$EXPECTED_LINK" ] || fail 'mz changed while downloading; refusing to overwrite it.'
else
    ln -s "$EXPECTED_LINK" "$LINK" || fail 'Cannot create ~/.local/bin/mz.'
    CREATED_LINK=1
fi
ln -s "releases/$name" "$STORE/.next"
mv -Tf "$STORE/.next" "$STORE/current"
ACTIVATED=1
output=$(MOZHI_NO_AI=1 "$LINK" --version) || fail 'Installed-link check failed; rolling back.'
[ "$output" = "Mozhi $VERSION" ] || fail 'Installed version mismatch; rolling back.'

if [ "$MODIFY_PATH" = 1 ]; then
    case ":${PATH:-}:" in
        *":$BIN_DIR:"*) ;;
        *)
            # .profile handles login shells; add the active interactive shell too.
            profiles=$HOME/.profile
            case "${SHELL:-}" in
                */bash)
                    if [ -f "$HOME/.bash_profile" ]; then profiles=$HOME/.bash_profile
                    elif [ -f "$HOME/.bash_login" ]; then profiles=$HOME/.bash_login; fi
                    profiles="$profiles
$HOME/.bashrc" ;;
                */zsh) profiles="$profiles
$HOME/.zprofile
$HOME/.zshrc" ;;
            esac
            old_ifs=$IFS; IFS='
'
            for profile in $profiles; do
                if ! [ -f "$profile" ] || ! grep -F -q "$BEGIN" "$profile"; then
                    printf '\n' >> "$profile"
                    path_block >> "$profile"
                fi
            done
            IFS=$old_ifs
            say 'Added a marked PATH block to your login/active shell profile. Open a new terminal.' ;;
    esac
fi
COMMITTED=1
STAGE=
say "Installed: $LINK"
say "$output"
say 'For this terminal: export PATH="$HOME/.local/bin:$PATH"; hash -r'
say 'This is the interpreter executable. npm-launcher package/app commands require the separate npm CLI.'
say 'Update/uninstall: download and SHA256-check the current website installer, then run it with update or uninstall.'
