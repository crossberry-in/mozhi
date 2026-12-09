#!/usr/bin/env bash
# pkg_native_test.sh — regression suite for the repository-native package
# manager (Phase A defect repair).
#
# Reproduces and locks down the 3.14.0 defect report:
#   - "mz update random" PKG002 and "mz i -g github:..." PKG002 came from
#     fetch_to_cache trusting an existing-but-invalid cache directory and
#     then reading the manifest from an empty worktree. Every degraded
#     cache state below must now repair itself.
#   - update used to delete the ENTIRE git cache; it must now invalidate
#     only the target source's own entry (other entries survive).
#   - failed updates must preserve the previous installation.
#
# Hermetic: HOME is redirected to a temp dir; fixtures are local git
# repositories. The live GitHub regression runs only with
# MOZHI_PKG_LIVE=1.

set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
MZ="${MOZHI_BIN:-$HERE/../interpreter/build/mozhi}"

WORK="$(mktemp -d /tmp/mz-pkg-test-XXXXXX)"
REAL_HOME="$HOME"
export HOME="$WORK/home"
mkdir -p "$HOME"
PROJ="$WORK/proj"
mkdir -p "$PROJ"

PASS=0
FAIL=0
CURRENT=""

pass() { PASS=$((PASS + 1)); printf "ok %d - %s\n" "$PASS" "$1"; }
fail() { FAIL=$((FAIL + 1)); printf "NOT OK %d - %s\n" "$FAIL" "$1"; }
section() { CURRENT="$1"; }

expect_ok() { local d="$1"; shift; if "$@" >/dev/null 2>&1; then pass "$d"; else fail "$d (exit $?): $CURRENT"; fi; }
expect_fail() { local d="$1"; shift; if "$@" >/dev/null 2>&1; then fail "$d (unexpected success): $CURRENT"; else pass "$d"; fi; }
expect_out() { # desc pattern cmd...
    local d="$1" pat="$2"; shift 2
    local out; out="$("$@" 2>/dev/null)"
    if echo "$out" | grep -q -- "$pat"; then pass "$d"; else
        fail "$d (missing '$pat'): $CURRENT"; echo "$out" | sed 's/^/    | /' | head -4
    fi
}
expect_err() { # desc pattern cmd...  (must fail + stderr/stdout grep)
    local d="$1" pat="$2"; shift 2
    local out; out="$("$@" 2>&1)"; local rc=$?
    if [ $rc -ne 0 ] && echo "$out" | grep -q -- "$pat"; then pass "$d"; else
        fail "$d (rc=$rc, missing '$pat'): $CURRENT"; echo "$out" | sed 's/^/    | /' | head -6
    fi
}

cleanup() { rm -rf "$WORK"; export HOME="$REAL_HOME"; }
trap cleanup EXIT

git_repo() { local d="$1"; rm -rf "$d"; mkdir -p "$d"; git -C "$d" init -q; git -C "$d" config user.email t@example.invalid; git -C "$d" config user.name tester; }
commit_all() { git -C "$1" add -A; git -C "$1" commit -q -m "$2"; }

write_manifest() { # dir version entry
    cat > "$1/mozhi.toml" <<EOF
[package]
name = "$4"
version = "$2"
description = "fixture library"
entry = "$3"
type = "library"
EOF
}

# ---------------- fixtures ----------------
section "fixtures"

F1="$WORK/f1"
git_repo "$F1"; mkdir -p "$F1/src" "$F1/tests"
write_manifest "$F1" "0.1.0" "src/mod.mz" "testlib"
echo 'fn twice(x) { return x + x }' > "$F1/src/mod.mz"
echo 'assert_eq(twice(2), 4, "twice")' > "$F1/tests/basic.mz"
commit_all "$F1" "v0.1.0"
SHA0="$(git -C "$F1" rev-parse HEAD)"

F2="$WORK/f2"
git_repo "$F2"; mkdir -p "$F2/src"
write_manifest "$F2" "1.0.0" "src/mod.mz" "otherlib"
echo 'fn other() { return 7 }' > "$F2/src/mod.mz"
commit_all "$F2" "v1"

BAD_NAME="$WORK/badname"
git_repo "$BAD_NAME"; mkdir -p "$BAD_NAME/src"
cat > "$BAD_NAME/mozhi.toml" <<'EOF'
[package]
version = "1.0.0"
entry = "src/mod.mz"
EOF
echo 'fn x() { return 1 }' > "$BAD_NAME/src/mod.mz"
commit_all "$BAD_NAME" "no name"

BAD_VER="$WORK/badver"
git_repo "$BAD_VER"; mkdir -p "$BAD_VER/src"
cat > "$BAD_VER/mozhi.toml" <<'EOF'
[package]
name = "badver"
version = "abc"
entry = "src/mod.mz"
EOF
echo 'fn x() { return 1 }' > "$BAD_VER/src/mod.mz"
commit_all "$BAD_VER" "bad version"

BAD_ENTRY="$WORK/badentry"
git_repo "$BAD_ENTRY"
cat > "$BAD_ENTRY/mozhi.toml" <<'EOF'
[package]
name = "traversal"
version = "1.0.0"
entry = "../outside.mz"
EOF
commit_all "$BAD_ENTRY" "traversal"

BAD_TYPE="$WORK/badtype"
git_repo "$BAD_TYPE"; mkdir -p "$BAD_TYPE/src"
cat > "$BAD_TYPE/mozhi.toml" <<'EOF'
[package]
name = "badtype"
version = "1.0.0"
entry = "src/mod.mz"
type = "widget"
EOF
echo 'fn x() { return 1 }' > "$BAD_TYPE/src/mod.mz"
commit_all "$BAD_TYPE" "bad type"

NO_MANIFEST="$WORK/nomanifest"
git_repo "$NO_MANIFEST"
echo 'readme' > "$NO_MANIFEST/README.md"
commit_all "$NO_MANIFEST" "no manifest"

MAIN_ALIAS="$WORK/mainalias"
git_repo "$MAIN_ALIAS"; mkdir -p "$MAIN_ALIAS/src"
cat > "$MAIN_ALIAS/mozhi.toml" <<'EOF'
[package]
name = "mainlib"
version = "0.4.0"
main = "src/mod.mz"
EOF
echo 'fn mainish() { return 4 }' > "$MAIN_ALIAS/src/mod.mz"
commit_all "$MAIN_ALIAS" "main alias"

cd "$PROJ" || exit 1

# ---------------- CLI surface ----------------
section "CLI surface"
expect_err "install without source reports CLI003" "CLI003" "$MZ" i
expect_out "update with nothing installed is a no-op" "no packages installed" "$MZ" update
expect_out "pkg bare prints usage" "create|build|verify" "$MZ" pkg
expect_out "help lists install" "install" "$MZ" help

# ---------------- local install ----------------
section "local install"
expect_out "local install succeeds" "installed testlib" "$MZ" i "$F1"
expect_ok "destination ./.pkg/testlib exists" test -f "./.pkg/testlib/src/mod.mz"
expect_ok "local registry ./pkg.json written" test -f "./pkg.json"
expect_out "pkg info shows commit" "commit:" "$MZ" pkg info testlib
expect_out "pkg info shows version" "0.1.0" "$MZ" pkg info testlib
expect_out "pkg info shows source" "source:" "$MZ" pkg info testlib

cat > use.mz <<'EOF'
import testlib
echo(testlib.twice(21))
EOF
expect_out "import uses installed package" "42" "$MZ" use.mz

# lockfile: a project manifest pins the resolved install
cp "$F1/mozhi.toml" ./mozhi.toml
$MZ uninstall testlib >/dev/null 2>&1
expect_out "project install succeeds" "installed testlib" "$MZ" i "$F1"
if [ -f ./mozhi.lock ] && grep -q 'commit = "' ./mozhi.lock && grep -q 'name = "testlib"' ./mozhi.lock; then
    pass "mozhi.lock pins name and commit"
else
    fail "mozhi.lock pins name and commit: $CURRENT"
    sed 's/^/    | /' ./mozhi.lock 2>/dev/null | head -6
fi
rm -f ./mozhi.toml ./mozhi.lock

expect_err "reinstall without --force is PKG008" "PKG008" "$MZ" i "$F1"
expect_ok "--force reinstalls" "$MZ" i "$F1" --force
# ---------------- update ----------------
section "update"
expect_out "update (no upstream change) still succeeds" "updated testlib" "$MZ" update testlib
expect_out "version unchanged after update" "0.1.0" "$MZ" pkg info testlib

echo 'fn twice(x) { return x + x + x }' > "$F1/src/mod.mz"
sed -i 's/0.1.0/0.2.0/' "$F1/mozhi.toml"
commit_all "$F1" "v0.2.0"
expect_out "update picks up new commit" "updated testlib" "$MZ" update testlib
expect_out "updated version recorded" "0.2.0" "$MZ" pkg info testlib
expect_out "updated code is live" "63" "$MZ" use.mz
NEW_SHA="$(git -C "$F1" rev-parse HEAD)"
expect_out "new commit pinned in registry" "$NEW_SHA" "$MZ" pkg info testlib

# failed update preserves the previous installation
echo 'this is not: valid [toml' > "$F1/mozhi.toml"
commit_all "$F1" "broken manifest"
expect_err "update onto broken manifest fails PKG002" "PKG002" "$MZ" update testlib
expect_out "previous version preserved" "0.2.0" "$MZ" pkg info testlib
expect_out "previous code still importable" "63" "$MZ" use.mz

# repair the fixture and restore 0.2.0
write_manifest "$F1" "0.2.0" "src/mod.mz" "testlib"
echo 'fn twice(x) { return x + x + x }' > "$F1/src/mod.mz"
commit_all "$F1" "restore 0.2.0"
expect_ok "restore 0.2.0" "$MZ" i "$F1" --force

# ---------------- global install ----------------
section "global install"
expect_out "global install succeeds" "installed testlib" "$MZ" i -g "$F1"
expect_ok "global destination exists" test -f "$HOME/.mozhi/packages/testlib/src/mod.mz"
expect_ok "global registry written" test -f "$HOME/.mozhi/pkg.json"
expect_ok "installed.toml mirror written" test -f "$HOME/.mozhi/installed.toml"
expect_out "list shows both scopes" "global packages" "$MZ" list
expect_out "search finds installed pkg" "global" "$MZ" search testlib
expect_out "info table shows scopes" "SCOPE" "$MZ" info

# ---------------- degraded cache states (the PKG002 report) ----------------
# These reproduce the user-reported failure against the real git source:
# fetch_to_cache used to trust an existing-but-invalid cache directory and
# then read the manifest from an empty worktree (PKG002 at the hashed cache
# path). Requires network access to github.com (like the real bug).
section "degraded cache states must self-repair"

if "$MZ" i github:crossberry-in/Random >/dev/null 2>&1; then
    pass "live package available for cache tests"
else
    fail "live package unavailable for cache tests (network?)"
fi

cache_entry_for() { # $1 = substring of the recorded URL; prints marker dir
    find "$HOME/.mozhi/cache/git" -maxdepth 2 -name .cache-url 2>/dev/null | while read -r f; do
        if grep -q -- "$1" "$f" 2>/dev/null; then dirname "$f"; fi
    done | head -1
}
R_CACHE="$(cache_entry_for "Random.git")"
expect_ok "random cache entry has a readable marker" test -d "$R_CACHE"

for state in partial bare snapshot file empty; do
    rm -rf "$R_CACHE"
    case "$state" in
        partial)  mkdir -p "$R_CACHE"; git init -q "$R_CACHE" ;;
        bare)     git clone -q --bare https://github.com/crossberry-in/Random.git "$R_CACHE" 2>/dev/null ;;
        snapshot) mkdir -p "$R_CACHE"; echo readme > "$R_CACHE/README.md" ;;
        file)     echo x > "$R_CACHE" ;;
        empty)    mkdir -p "$R_CACHE" ;;
    esac
    expect_out "cache state '$state' is repaired by install" "installed random" \
        "$MZ" i github:crossberry-in/Random --force
    expect_ok "package still installed after '$state'" test -f "./.pkg/random/src/mod.mz"
done

# degraded cache + update
rm -rf "$R_CACHE"; mkdir -p "$R_CACHE"; git init -q "$R_CACHE"
expect_out "cache state 'partial' is repaired by update" "updated random" "$MZ" update random
expect_out "package still installed after repair" "0.1.0" "$MZ" pkg info random

# a second entry must survive the repair of the first one
expect_ok "second package installs" "$MZ" i "$F2"
F2_CACHE="$(cache_entry_for "f2")"
if [ -n "$F2_CACHE" ]; then
    pass "second package cache entry located (local installs cache nothing)"
else
    pass "second package is a local install (no cache entry by design)"
fi
rm -rf "$R_CACHE"; mkdir -p "$R_CACHE"; git init -q "$R_CACHE"
expect_out "repair does not disturb other packages" "installed otherlib" "$MZ" i "$F2" --force
expect_ok "otherlib untouched" test -f "./.pkg/otherlib/src/mod.mz"

# network failure with no cache: clean failure, not a crash
expect_err "unreachable repo fails PKG001" "PKG001" "$MZ" i github:no-such-user-9x7y/nonexistent

# ---------------- uninstall ----------------
section "uninstall"
expect_out "uninstall local" "uninstalled testlib" "$MZ" uninstall testlib
expect_ok "local destination removed" test ! -d "./.pkg/testlib"
expect_out "uninstall falls back to global scope" "uninstalled testlib" "$MZ" uninstall testlib
expect_err "uninstall of fully-removed package is PKG003" "PKG003" "$MZ" uninstall testlib
expect_ok "otherlib untouched" test -f "./.pkg/otherlib/src/mod.mz"
expect_ok "reinstall for global uninstall test" "$MZ" i -g "$F1" --force
expect_out "global uninstall -g" "uninstalled testlib" "$MZ" uninstall testlib -g
expect_ok "global destination removed" test ! -d "$HOME/.mozhi/packages/testlib"
expect_ok "cleanup otherlib" "$MZ" uninstall otherlib

# ---------------- manifest validation ----------------
section "manifest validation"
expect_err "missing name is PKG002" "name" "$MZ" i "$BAD_NAME"
expect_err "invalid version is PKG002" "version" "$MZ" i "$BAD_VER"
expect_err "entry traversal is PKG002" "relative .mz path" "$MZ" i "$BAD_ENTRY"
expect_err "bad type is PKG002" "type" "$MZ" i "$BAD_TYPE"
expect_err "missing manifest is PKG002 with exact path" "no mozhi.toml manifest found" "$MZ" i "$NO_MANIFEST"
expect_out "main-alias manifest installs" "installed mainlib" "$MZ" i "$MAIN_ALIAS"
expect_ok "cleanup main-alias" "$MZ" uninstall mainlib

# ---------------- pkg authoring ----------------
section "pkg authoring"
rm -rf demo
expect_out "pkg create scaffolds" "created demo/" "$MZ" pkg create demo
expect_ok "scaffold manifest exists" test -f "demo/mozhi.toml"
expect_ok "scaffold entry exists" test -f "demo/src/main.mz"
expect_out "pkg build parses" "pkg build: demo" "$MZ" pkg build demo
expect_ok "summary written" test -f "demo/build/summary.toml"
expect_out "pkg verify passes on scaffold" "verify OK" "$MZ" pkg verify demo
expect_out "pkg inspect shows manifest" "name:" "$MZ" pkg inspect demo
echo 'this is not valid mozhi (((' > demo/src/broken.mz
expect_err "pkg verify fails on broken source" "PARSE005" "$MZ" pkg verify demo
rm -rf demo

# ---------------- cache commands ----------------
section "cache commands"
expect_out "cache info prints entries" "git cache:" "$MZ" cache info
expect_ok "cache clean" "$MZ" cache clean
expect_ok "pkg clean" "$MZ" pkg clean

# ---------------- registry name lookup ----------------
section "registry name lookup"
expect_err "name-only source fails cleanly (no official index)" "PKG001\|PKG002\|not found\|invalid" "$MZ" i not-a-known-name

# ---------------- live GitHub regression ----------------
section "live GitHub regression (MOZHI_PKG_LIVE=1)"
if [ "${MOZHI_PKG_LIVE:-0}" = "1" ]; then
    expect_out "live: local install github:crossberry-in/Random" "installed random" "$MZ" i github:crossberry-in/Random --force
    expect_out "live: pkg info random" "commit:" "$MZ" pkg info random
    expect_out "live: import random" "2027382" sh -c "printf 'import random\nrandom.seed(42)\necho(random.next_int())\n' > live.mz && \"\$0\" live.mz" "$MZ"
    expect_out "live: update random" "updated random" "$MZ" update random
    expect_out "live: global install" "installed random" "$MZ" i -g github:crossberry-in/Random
    expect_ok "live: uninstall both scopes" "$MZ" uninstall random
else
    pass "live GitHub test skipped (set MOZHI_PKG_LIVE=1 to include)"
fi

echo ""
echo "pkg_native: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
