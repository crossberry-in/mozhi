#!/usr/bin/env bash
# pkg_registry_test.sh — dynamic MZLib registry configuration + publisher-
# aware package resolution (`mz registry`, `mz pkg add`).
#
# Hermetic: the registry config document, the MZLib API surface and every
# GitHub endpoint point at a local pkg_mock_server.py instance via
# MOZHI_REGISTRY_CONFIG_URL / MOZHI_MZLIB_URL / MOZHI_GH_API /
# MOZHI_GH_RAW / MOZHI_GH_DOWNLOAD. HOME and MOZHI_HOME are redirected to
# a temp dir; no real network is touched.
#
# Publisher packages ship as binary-only MZX releases (the same
# manifest-first + checksum-verified pipeline pkg_fast_test.sh covers),
# so installs exercise the real native release machinery end to end.
#
# Covered (registry integration spec):
#   A. registry config: valid/invalid JSON, schema_version, http scheme,
#      untrusted host, domain change via JSON, refresh, offline fallback
#      to the last known-good config
#   B. publisher resolution: official-first hit, alternatives discovery
#      (listed, never auto-installed, exit 3), explicit publisher install,
#      explicit miss (no fallback), unverified blocked, version pin,
#      invalid publisher id
#   C. install via identity: checksum mismatch rejection, platform
#      rejection from registry metadata, unreachable registry
#   D. backward compatibility: bare `mz search`, direct github: installs,
#      pkg list/info unchanged, search filters (--all/--official/--publisher)
#
# Run from anywhere:  bash tests/pkg_registry_test.sh
set -u
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
MZ="${MZ:-$REPO_ROOT/interpreter/build/mozhi}"

if [ ! -x "$MZ" ]; then
  echo "pkg_registry: interpreter not built — run make -C interpreter first" >&2
  exit 1
fi

PASS=0; FAIL=0
WORK="$(mktemp -d /tmp/mozhi-registry-test.XXXXXX)"
MOCKFIX="$WORK/fixture"
MOCKPORT="${MOCKPORT:-18831}"
MOCKPID=""
cleanup() {
    [ -n "$MOCKPID" ] && kill "$MOCKPID" 2>/dev/null
    if [ "${MZ_REGISTRY_KEEP:-0}" = "1" ]; then
        echo "kept workdir: $WORK"
    else
        rm -rf "$WORK"
    fi
}
trap cleanup EXIT

ok()   { PASS=$((PASS+1)); echo "  registry: $1"; }
bad()  { FAIL=$((FAIL+1)); echo "  registry: FAIL — $1"; }

# check_rc <desc> <expected_rc> <cmd...>
check_rc() {
    local desc="$1" want="$2"; shift 2
    "$@" >/dev/null 2>&1
    local rc=$?
    if [ "$rc" = "$want" ]; then ok "$desc"; else bad "$desc (rc=$rc want=$want)"; fi
}

# assert_out <desc> <pattern> <cmd...>   (ERE on stdout+stderr)
assert_out() {
    local desc="$1" pattern="$2"; shift 2
    if "$@" 2>&1 | grep -qE "$pattern"; then ok "$desc"; else
        bad "$desc: pattern not found: $pattern"; fi
}
# assert_noout <desc> <pattern> <cmd...>  (pattern must NOT appear)
assert_noout() {
    local desc="$1" pattern="$2"; shift 2
    if "$@" 2>&1 | grep -qE "$pattern"; then
        bad "$desc: unexpected output: $pattern"; else ok "$desc"; fi
}
# assert_file <desc> <path>
assert_file() {
    if [ -e "$2" ]; then ok "$1"; else bad "$1 (missing: $2)"; fi
}
# assert_nofile <desc> <path>
assert_nofile() {
    if [ -e "$2" ]; then bad "$1 (exists: $2)"; else ok "$1"; fi
}

export HOME="$WORK/home"
export MOZHI_HOME="$HOME/.mozhi"
export MZ_NO_UI=1
export MZ_PKG_NO_CACHE=1          # deterministic: no stale http cache reuse
export MOZHI_REGISTRY_TTL="-1"    # always re-fetch the config document
mkdir -p "$MOCKFIX" "$HOME" "$WORK/app"

start_mock() {
    python3 "$SCRIPT_DIR/pkg_mock_server.py" "$MOCKPORT" "$MOCKFIX" >/dev/null 2>&1 &
    MOCKPID=$!
    for _ in $(seq 1 50); do
        python3 -c "import socket; socket.create_connection(('127.0.0.1', $MOCKPORT), 0.2)" 2>/dev/null && return 0
        sleep 0.1
    done
    echo "FAIL: mock server did not start"; exit 1
}
start_mock

BASE="http://127.0.0.1:$MOCKPORT"
export MOZHI_GH_API="$BASE/gh"
export MOZHI_GH_RAW="$BASE/raw"
export MOZHI_GH_DOWNLOAD="$BASE/dl"
export MOZHI_REGISTRY_URL="$BASE/mozhi-registry.json"
export MOZHI_MZLIB_URL="$BASE"    # hermetic API override (documented contract)
export MOZHI_REGISTRY_CONFIG_URL="$BASE/registry-config.json"

CONFIG="$MOCKFIX/registry-config.json"
write_config() { # write_config <json-text>
    printf '%s' "$1" > "$CONFIG"
}
VALID_CONFIG='{
  "schema_version": 1,
  "registry": {
    "name": "MZLib",
    "package_url": "https://mzlib.vercel.app",
    "enabled": true,
    "default_publisher": "crossberry-in"
  }
}'
RENAMED_CONFIG='{
  "schema_version": 1,
  "registry": {
    "name": "MZLib",
    "package_url": "https://registry-change-test.example.com",
    "enabled": true,
    "default_publisher": "crossberry-in"
  }
}'

mkdir -p "$MOCKFIX/mzlib" "$MOCKFIX/assets" "$MOCKFIX/releases"
PLATFORM="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)"

# ---------------------------------------------------------------- releases
# publisher packages ship binary-only MZX releases (manifest via
# /raw/<owner>/<repo>/HEAD/mozhi.toml, release assets via
# /dl/<owner>/<repo>/...). Each publisher builds its own artifact because
# the installer verifies the container identity (name AND version)
# against the release manifest.
mk_publisher_release() { # mk_publisher_release <owner> <repo> <version>
    local owner="$1" repo="$2" ver="$3"
    local raw="$MOCKFIX/raw/$owner/$repo/HEAD"
    mkdir -p "$raw"
    cat > "$raw/mozhi.toml" <<EOF
[package]
name = "datetime"
version = "$ver"
description = "datetime helpers by $owner"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "$repo.mzx"
install = "binary-only"
exclude_source = true

[build]
language = "c"
sources = ["module/*.c"]

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
add = 2
EOF
    # build this publisher's artifact (identity: datetime <ver>)
    local srcdir="$WORK/src/$repo"
    mkdir -p "$srcdir/module" "$srcdir/build"
    cp "$REPO_ROOT/tests/fixtures/mzx-hello-mod/module/hello_module.c" "$srcdir/module/"
    cp "$REPO_ROOT/docs/templates/mzx_value_helpers.c" "$srcdir/helpers.c"
    cc -shared -fPIC -I"$REPO_ROOT/interpreter/include" -O1 \
       "$srcdir/module/hello_module.c" "$srcdir/helpers.c" \
       -o "$srcdir/build/datetime.so" 2>"$WORK/cc-$repo.err" \
        || { echo "FAIL: fixture .so compile ($repo): $(head -2 "$WORK/cc-$repo.err")"; exit 1; }
    cat > "$srcdir/mozhi.toml" <<EOF
[package]
name = "datetime"
version = "$ver"
description = "$repo fixture artifact"
type = "library"

[release]
enabled = true
format = "mzx"
artifact = "$repo.mzx"
install = "binary-only"
exclude_source = true

[build]
language = "c"
sources = ["module/*.c"]

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
hello = 0
add = 2
EOF
    "$MZ" pkg build --format mzx "$srcdir" > "$WORK/build-$repo.out" 2>&1 \
        || { echo "FAIL: fixture artifact build ($repo): $(tail -2 "$WORK/build-$repo.out")"; exit 1; }
    local art="$srcdir/build/$repo.mzx"
    local artsha
    artsha="$(sha256sum "$art" | cut -d' ' -f1)"
    local slug="$MOCKFIX/assets/${owner}__${repo}"
    mkdir -p "$slug"
    cp "$art" "$slug/$repo.mzx"
    printf '%s  %s.mzx\n' "$artsha" "$repo" > "$slug/$repo.mzx.sha256"
    cat > "$MOCKFIX/releases/${owner}__${repo}__latest.json" <<EOF
{"tag_name": "v$ver",
 "assets": [
   {"name": "$repo.mzx", "size": $(stat -c%s "$slug/$repo.mzx"),
    "url": "$BASE/gh/repos/$owner/$repo/releases/assets/$repo.mzx",
    "browser_download_url": "$BASE/dl/$owner/$repo/releases/download/v$ver/$repo.mzx"},
   {"name": "$repo.mzx.sha256", "size": 76,
    "url": "$BASE/gh/repos/$owner/$repo/releases/assets/$repo.mzx.sha256",
    "browser_download_url": "$BASE/dl/$owner/$repo/releases/download/v$ver/$repo.mzx.sha256"}
 ]}
EOF
    cp "$MOCKFIX/releases/${owner}__${repo}__latest.json" \
       "$MOCKFIX/releases/${owner}__${repo}__tag_v$ver.json"
}

# ---------------------------------------------------------------- packages
# MZLib package records as a JSON LIST (the live /api/search contract;
# list order models the registry index, exact lookup takes the first
# name match). Datetime exists under several publishers — the identity
# namespace is publisher/name, never the bare name.
OFFICIAL_DATETIME='{"name":"datetime","owner":"crossberry-in","fullName":"crossberry-in/datetime","version":"1.2.0","description":"official datetime helpers","author":"crossberry-in","license":"MIT","category":"Dates & Time","categorySlug":"dates-time","tags":["datetime"],"verified":true,"sample":false,"type":"library","install":"mz i github:cbdemo/datetime","stars":0,"updatedAt":"2026-12-17T10:55:24Z","verifiedAt":"2026-12-17T22:48:58Z","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":true,"module":"hello_mod","abi":1,"platforms":["'"$PLATFORM"'"]}'
DEVX_DATETIME='{"name":"datetime","owner":"developer-x","fullName":"developer-x/datetime","version":"0.9.1","description":"datetime helpers by developer-x","author":"developer-x","license":"MIT","category":"Dates & Time","categorySlug":"dates-time","tags":["datetime"],"verified":true,"sample":false,"type":"library","install":"mz i github:devx/alt-datetime","stars":0,"updatedAt":"2026-12-17T10:55:24Z","verifiedAt":"2026-12-17T22:48:58Z","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":true,"module":"hello_mod","abi":1,"platforms":["'"$PLATFORM"'"]}'
USERY_DATETIME='{"name":"datetime","owner":"user-y","fullName":"user-y/datetime","version":"0.8.0","description":"datetime helpers by user-y","author":"user-y","license":"MIT","category":"Dates & Time","categorySlug":"dates-time","tags":["datetime"],"verified":true,"sample":false,"type":"library","install":"mz i github:usery/alt-datetime2","stars":0,"updatedAt":"2026-12-17T10:55:24Z","verifiedAt":"2026-12-17T22:48:58Z","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":true,"module":"hello_mod","abi":1,"platforms":["'"$PLATFORM"'"]}'
DEVBAD_DATETIME='{"name":"datetime","owner":"dev-bad","fullName":"dev-bad/datetime","version":"0.1.0","description":"unverified datetime","author":"dev-bad","license":"","category":"Dates & Time","categorySlug":"dates-time","tags":["datetime"],"verified":false,"sample":false,"type":"library","install":"mz i github:devbad/unv-datetime","stars":0,"updatedAt":"2026-12-17T10:55:24Z","verifiedAt":"","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":true,"module":"hello_mod","abi":1,"platforms":["'"$PLATFORM"'"]}'
SHADY_RECORD='{"name":"shady","owner":"dev-bad","fullName":"dev-bad/shady","version":"0.9.0","description":"unverified publisher","author":"dev-bad","license":"","category":"Misc","categorySlug":"misc","tags":["shady"],"verified":false,"sample":false,"type":"library","install":"mz i github:devbad/unv-datetime","stars":0,"updatedAt":"2026-12-17T10:55:24Z","verifiedAt":"","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":true,"module":"hello_mod","abi":1,"platforms":["'"$PLATFORM"'"]}'
EVILDT_RECORD='{"name":"evildt","owner":"crossberry-in","fullName":"crossberry-in/evildt","version":"1.2.0","description":"record pointing at a poisoned release","author":"crossberry-in","license":"MIT","category":"Dates & Time","categorySlug":"dates-time","tags":["datetime"],"verified":true,"sample":false,"type":"library","install":"mz i github:cbdemo/evil","stars":0,"updatedAt":"2026-12-17T10:55:24Z","verifiedAt":"2026-12-17T22:48:58Z","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":true,"module":"hello_mod","abi":1,"platforms":["'"$PLATFORM"'"]}'
WRONGPLAT_RECORD='{"name":"wrongplat","owner":"mozhi-cb","fullName":"mozhi-cb/wrongplat","version":"0.1.0","description":"platform-limited module","author":"mozhi-cb","license":"","category":"Web","categorySlug":"web","tags":["plat"],"verified":true,"sample":false,"type":"library","install":"mz i github:cbdemo/wrongplat","stars":0,"updatedAt":"2026-12-17T10:55:24Z","verifiedAt":"2026-12-17T22:48:58Z","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":true,"module":"wp","abi":1,"platforms":["linux-unknown-arch"]}'
GEOM_RECORD='{"name":"geom","owner":"crossberry-in","fullName":"crossberry-in/geom","version":"1.0.0","description":"official geometry helpers","author":"crossberry-in","license":"MIT","category":"Math","categorySlug":"math","tags":["geom","math"],"verified":true,"sample":false,"type":"library","install":"mz i github:cbdemo/geom","stars":0,"updatedAt":"2026-12-05T08:43:19Z","verifiedAt":"2026-12-17T22:50:33Z","manifestFile":"mozhi.toml","files":[],"binaryOnlyMZX":false,"module":"","abi":0,"platforms":[]}'
SAMPLE_RECORD='{"name":"sample","owner":"","fullName":"sample","version":"0.1.0","description":"structure demo, not a verified package","author":"","license":"","category":"Sample","categorySlug":"sample","tags":["sample"],"verified":false,"sample":true,"type":"library","install":"","stars":0,"updatedAt":"2026-12-17T22:48:58Z","verifiedAt":"","manifestFile":"","files":[],"binaryOnlyMZX":false,"module":"","abi":0,"platforms":[]}'

write_packages() { # write_packages <include_official_datetime: 1|0>
    python3 - "$MOCKFIX/mzlib/packages.json" "$1" \
        "$OFFICIAL_DATETIME" "$DEVX_DATETIME" "$USERY_DATETIME" \
        "$DEVBAD_DATETIME" "$SHADY_RECORD" "$EVILDT_RECORD" \
        "$WRONGPLAT_RECORD" "$GEOM_RECORD" "$SAMPLE_RECORD" <<'PYEOF'
import json, sys
dest, include_official = sys.argv[1], sys.argv[2] == "1"
others = [json.loads(s) for s in sys.argv[3:]]
pkgs = []
if include_official:
    pkgs.append(others[0])               # official first = exact-lookup hit
pkgs.extend(others[1:])                  # devx, usery, devbad, shady, evil,
with open(dest, "w") as f:               # wrongplat, geom, sample
    json.dump(pkgs, f, indent=2)
PYEOF
}
# keep only datetime records that fail the verified-publisher policy
strip_verified_datetimes() {
    python3 - "$MOCKFIX/mzlib/packages.json" <<'PYEOF'
import json, sys
dest = sys.argv[1]
with open(dest) as f:
    pkgs = json.load(f)
pkgs = [p for p in pkgs
        if not (p.get("name") == "datetime" and p.get("verified"))]
with open(dest, "w") as f:
    json.dump(pkgs, f, indent=2)
PYEOF
}

cat > "$MOCKFIX/mzlib/health.json" <<'EOF'
{"success":true,"data":{"service":"mz lib","dataMode":"github",
 "counts":{"packages":9,"verified":6,"categories":5},
 "catalogUpdated":"2026-12-23T09:30:39Z"},"meta":null,"error":null}
EOF

mk_publisher_release cbdemo datetime    1.2.0
mk_publisher_release devx   alt-datetime  0.9.1
mk_publisher_release usery  alt-datetime2 0.8.0
mk_publisher_release devbad unv-datetime  0.1.0

# poisoned release: right artifact name and identity, wrong checksum sidecar
mkdir -p "$MOCKFIX/raw/cbdemo/evil/HEAD" "$MOCKFIX/assets/cbdemo__evil"
cp "$MOCKFIX/raw/cbdemo/datetime/HEAD/mozhi.toml" \
   "$MOCKFIX/raw/cbdemo/evil/HEAD/mozhi.toml"
cp "$MOCKFIX/assets/cbdemo__datetime/datetime.mzx" \
   "$MOCKFIX/assets/cbdemo__evil/datetime.mzx"
printf '0000000000000000000000000000000000000000000000000000000000000000  datetime.mzx\n' \
    > "$MOCKFIX/assets/cbdemo__evil/datetime.mzx.sha256"
EVILASSET="$MOCKFIX/assets/cbdemo__datetime/datetime.mzx"
cat > "$MOCKFIX/releases/cbdemo__evil__latest.json" <<EOF
{"tag_name": "v1.2.0",
 "assets": [
   {"name": "datetime.mzx", "size": $(stat -c%s "$EVILASSET"),
    "url": "$BASE/gh/repos/cbdemo/evil/releases/assets/datetime.mzx",
    "browser_download_url": "$BASE/dl/cbdemo/evil/releases/download/v1.2.0/datetime.mzx"},
   {"name": "datetime.mzx.sha256", "size": 76,
    "url": "$BASE/gh/repos/cbdemo/evil/releases/assets/datetime.mzx.sha256",
    "browser_download_url": "$BASE/dl/cbdemo/evil/releases/download/v1.2.0/datetime.mzx.sha256"}
 ]}
EOF

write_config "$VALID_CONFIG"
write_packages 1

cd "$WORK/app"

echo "== A. dynamic registry configuration =="
# A1: valid config resolves, validated, drives the API base + publisher
assert_out "A1 config resolves (validated)" "schema:        v1 \(validated\)" \
    env -u MOZHI_MZLIB_URL "$MZ" registry show
assert_out "A1 default publisher from config" "publisher:     crossberry-in \(official\)" \
    env -u MOZHI_MZLIB_URL "$MZ" registry show
# A2: config domain is authoritative (JSON-only domain change, no hardcode)
write_config "$RENAMED_CONFIG"
assert_out "A2 domain change honored via JSON" \
    "api base:      https://registry-change-test.example.com" \
    env -u MOZHI_MZLIB_URL "$MZ" registry show
assert_out "A2 health probe follows the config domain" \
    "health:        unreachable" \
    env -u MOZHI_MZLIB_URL "$MZ" registry status
write_config "$VALID_CONFIG"
assert_out "A2 config restored" "api base:      https://mzlib.vercel.app" \
    env -u MOZHI_MZLIB_URL "$MZ" registry show
# A3: invalid JSON rejected, last known-good config takes over
write_config '{ this is not json'
assert_out "A3 invalid JSON rejected" "registry config rejected" "$MZ" registry show
assert_out "A3 last-known-good in effect" "mode:          offline — last known-good config" \
    "$MZ" registry show
# A4: missing package_url rejected
write_config '{"schema_version":1,"registry":{"name":"MZLib"}}'
assert_out "A4 missing package_url rejected" "package_url is missing" "$MZ" registry show
# A5: http (non-https) rejected
write_config '{"schema_version":1,"registry":{"name":"MZLib","package_url":"http://mzlib.example.com","enabled":true}}'
assert_out "A5 http scheme rejected" "package_url must use https" "$MZ" registry show
# A6: untrusted hosts rejected
write_config '{"schema_version":1,"registry":{"name":"MZLib","package_url":"https://192.168.1.10","enabled":true}}'
assert_out "A6 private-range host rejected" "IPv4 literal|private/loopback range" "$MZ" registry show
write_config '{"schema_version":1,"registry":{"name":"MZLib","package_url":"https://intranet.corp.internal","enabled":true}}'
assert_out "A6 reserved-suffix host rejected" "reserved suffix" "$MZ" registry show
# A7: unsupported schema_version rejected
write_config '{"schema_version":2,"registry":{"name":"MZLib","package_url":"https://mzlib.vercel.app","enabled":true}}'
assert_out "A7 schema_version 2 rejected" "unsupported schema_version 2" "$MZ" registry show
# A8: disabled registry blocks package operations
write_config '{"schema_version":1,"registry":{"name":"MZLib","package_url":"https://mzlib.vercel.app","enabled":false}}'
assert_out "A8 disabled registry blocks pkg add" "REG002" "$MZ" pkg add datetime
write_config "$VALID_CONFIG"
# A9: refresh re-fetches and revalidates
check_rc  "A9 refresh succeeds" 0 "$MZ" registry refresh
assert_out "A9 refresh reports config" "registry config refreshed" "$MZ" registry refresh
# A10: offline fallback — server down, cached config keeps show working
kill "$MOCKPID" 2>/dev/null; MOCKPID=""
sleep 0.3
assert_out "A10 offline: last-known-good config still resolves" \
    "mode:          offline — last known-good config" "$MZ" registry show
check_rc  "A10 offline: show still succeeds" 0 "$MZ" registry show
start_mock
# A11: verify checklist passes on the valid config + mock health
check_rc  "A11 verify passes" 0 "$MZ" registry verify
assert_out "A11 verify lists https check" "\[ok\] https transport" "$MZ" registry verify

echo "== B. publisher-aware resolution (mz pkg add) =="
# B1: bare name resolves the official publisher's record and installs it
check_rc  "B1 official-first install" 0 "$MZ" pkg add datetime
assert_out "B1 identity trail names the official publisher" \
    "identity: crossberry-in/datetime@1.2.0 \(verified\)" \
    "$MZ" pkg add datetime --force
assert_out "B1 registered in pkg.json with source" \
    "github:cbdemo/datetime" sh -c 'cat pkg.json'
assert_file "B1 binary module installed" \
    "$WORK/app/.pkg/datetime/datetime.mzx"
check_rc  "B1 duplicate install refused (PKG008)" 1 "$MZ" pkg add datetime
# B2: official missing -> alternatives listed, NOTHING installed, exit 3
rm -rf .pkg pkg.json
write_packages 0
assert_out "B2 official-missing banner" "Official package not found: crossberry-in/datetime" \
    "$MZ" pkg add datetime
assert_out "B2 alternative 1 listed" "1\. developer-x/datetime" "$MZ" pkg add datetime
assert_out "B2 alternative 2 listed" "2\. user-y/datetime" "$MZ" pkg add datetime
assert_out "B2 no auto-install warning" "Nothing was installed" "$MZ" pkg add datetime
assert_out "B2 explicit-choice hint" "To install: mz pkg add developer-x/datetime" \
    "$MZ" pkg add datetime
check_rc  "B2 exit code 3 (explicit choice required)" 3 "$MZ" pkg add datetime
assert_nofile "B2 nothing installed" "$WORK/app/.pkg/datetime"
assert_nofile "B2 no registry entry written" "$WORK/app/pkg.json"
# B2b: unverified alternatives are excluded from the list
assert_noout "B2 unverified publisher excluded" "dev-bad/datetime" "$MZ" pkg add datetime
# B3: explicit alternative publisher installs exactly that identity
check_rc  "B3 explicit alternative install" 0 "$MZ" pkg add developer-x/datetime
assert_out "B3 identity trail" "identity: developer-x/datetime@0\.9\.1" \
    "$MZ" pkg add developer-x/datetime --force
rm -rf .pkg pkg.json
# B4: explicit publisher miss never falls back, reports the exact identity
assert_out "B4 explicit miss reports exact identity" "Package not found: ghost/datetime" \
    "$MZ" pkg add ghost/datetime
check_rc  "B4 explicit miss fails" 1 "$MZ" pkg add ghost/datetime
# B5: explicit official-publisher miss is an exact-identity miss too
write_packages 0
assert_out "B5 explicit official miss (record absent)" "PKG017" \
    "$MZ" pkg add crossberry-in/datetime
check_rc  "B5 explicit official miss fails" 1 "$MZ" pkg add crossberry-in/datetime
# B5b: explicit publisher whose served owner differs -> exact identity error
assert_out "B5b owner mismatch reported" "PKG017" "$MZ" pkg add someone-else/datetime
write_packages 1
# B6: no verified candidates anywhere -> documented not-found text
strip_verified_datetimes
assert_out "B6 package not found message" "Package not found: datetime" "$MZ" pkg add datetime
assert_out "B6 no verified packages message" "No verified packages were found\." \
    "$MZ" pkg add datetime
check_rc  "B6 not-found fails" 1 "$MZ" pkg add datetime
write_packages 1
# B7: unverified explicit publisher blocked (PKG018), override works
check_rc  "B7 unverified blocked" 1 "$MZ" pkg add dev-bad/shady
check_rc  "B7 --allow-unverified override" 0 "$MZ" pkg add dev-bad/shady --allow-unverified
rm -rf .pkg pkg.json
# B8: version pin — mismatch refused, match accepted
check_rc  "B8 version pin mismatch refused" 1 "$MZ" pkg add crossberry-in/datetime@9.9.9
check_rc  "B8 version pin match accepted" 0 "$MZ" pkg add crossberry-in/datetime@1.2.0
rm -rf .pkg pkg.json
# B9: invalid publisher id / malformed spec
check_rc  "B9 invalid publisher id" 1 "$MZ" pkg add 'bad pub!/datetime'
check_rc  "B9 too many slashes" 1 "$MZ" pkg add 'a/b/datetime'
check_rc  "B9 empty version" 1 "$MZ" pkg add 'datetime@'

echo "== C. install pipeline through a registry identity =="
# C1: checksum mismatch on the release -> PKG016, nothing installed
assert_out "C1 checksum mismatch reported (PKG016)" "PKG016" "$MZ" pkg add crossberry-in/evildt
assert_out "C1 tampered artifact reported" "was tampered with" "$MZ" pkg add crossberry-in/evildt
assert_nofile "C1 nothing installed" "$WORK/app/.pkg/evildt"
check_rc  "C1 poisoned install fails" 1 "$MZ" pkg add crossberry-in/evildt
# C2: platform mismatch from registry metadata, rejected BEFORE download
assert_out "C2 unsupported platform rejected (PKG013)" "PKG013" "$MZ" pkg add mozhi-cb/wrongplat
assert_nofile "C2 no artifact downloaded" "$WORK/app/.pkg/wrongplat"
# C3: registry unreachable -> clean REG003 error (no crash, no install)
kill "$MOCKPID" 2>/dev/null; MOCKPID=""
sleep 0.3
assert_out "C3 unreachable registry reported" "REG003" "$MZ" pkg add crossberry-in/geom
check_rc  "C3 unreachable fails cleanly" 1 "$MZ" pkg add crossberry-in/geom
start_mock

echo "== D. backward compatibility =="
# D1: bare search unchanged (rows now labeled with the publisher)
assert_out "D1 bare search still lists registry rows" \
    "registry package\(s\) matching 'geom'" "$MZ" search geom
assert_out "D1 rows carry publisher identity" "crossberry-in/geom" "$MZ" search geom
# D2: search filters
assert_out "D2 --official filters to crossberry-in" "\(official only\)" \
    "$MZ" search datetime --official
assert_out "D2 --publisher filters to one publisher" "developer-x/datetime" \
    "$MZ" search datetime --publisher developer-x
check_rc  "D2 --all succeeds" 0 "$MZ" search datetime --all
# D3: direct github: install unchanged (binary release path)
check_rc  "D3 direct github install works" 0 "$MZ" i github:usery/alt-datetime2
assert_file "D3 installed" "$WORK/app/.pkg/datetime/alt-datetime2.mzx"
rm -rf .pkg pkg.json
# D4: pkg list / info unchanged
check_rc  "D4 pkg list works" 0 "$MZ" pkg list
check_rc  "D4 pkg info works" 0 "$MZ" pkg info
# D5: pkg subcommand surface unchanged (add listed, nothing else moved)
assert_out "D5 pkg usage lists add" "mz pkg add" "$MZ" pkg
# D6: local-path specs keep routing to the classic installer
mkdir -p "$WORK/localpkg"
cat > "$WORK/localpkg/mozhi.toml" <<'EOF'
[package]
name = "localdt"
version = "0.3.0"
description = "local fixture"
entry = "main.mz"
EOF
printf 'fn hello_local() { return "local-ok" }\n' > "$WORK/localpkg/main.mz"
check_rc  "D6 local directory install via pkg add" 0 "$MZ" pkg add "$WORK/localpkg"
assert_file "D6 local package installed" "$WORK/app/.pkg/localdt/main.mz"

echo ""
echo "registry: $PASS passed, $FAIL failed"
if [ "$FAIL" -gt 0 ]; then exit 1; fi
exit 0
