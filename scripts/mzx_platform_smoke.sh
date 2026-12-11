#!/usr/bin/env bash
# ============================================================
# smoke test: [release.platforms] selection + PKG013 fail-closed
# + MOZHI_MZX_PLATFORM stamping (3.15.1)
# Usage: bash scripts/mzx_platform_smoke.sh [path-to-mozhi]
# ============================================================
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd)"
MZ="${1:-$REPO/interpreter/build/mozhi}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
export MOZHI_HOME="$WORK/mozhi-home"
export MOZHI_PACKAGES="$WORK/pkgs"
export MOZHI_MODULE_CACHE="$MOZHI_HOME/module-cache"
mkdir -p "$MOZHI_PACKAGES"
SELF_PLAT="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m | sed 's/^amd64$/x86_64/')"
echo "== platform: $SELF_PLAT"

PKG="$WORK/pkg/hello-mod"
mkdir -p "$PKG/build" "$PKG/module"
cp "$REPO/tests/fixtures/mzx-hello-mod/module/hello_module.c" "$PKG/module/hello_module.c"
cp "$REPO/docs/templates/mzx_value_helpers.c" "$PKG/module/helpers.c"
cp "$REPO/tests/fixtures/mzx-hello-mod/mozhi.toml" "$PKG/mozhi.toml"
cc -shared -fPIC -I"$REPO/interpreter/include" -o "$PKG/build/hello-mod.so" \
   "$PKG/module/hello_module.c" "$PKG/module/helpers.c"
"$MZ" pkg build --format mzx "$PKG" >"$WORK/build.out" 2>&1 || { echo "FAIL: base build"; cat "$WORK/build.out"; exit 1; }
echo "== base artifact built"

# a foreign-platform stamped container (never loadable here — for selection tests)
MOZHI_MZX_PLATFORM=linux-aarch64 "$MZ" pkg build --format mzx "$PKG" >"$WORK/build2.out" 2>&1 \
  && echo "== stamped build ok" || { echo "FAIL: stamped build"; cat "$WORK/build2.out"; exit 1; }
rg -q "linux-aarch64 — stamped via MOZHI_MZX_PLATFORM" "$WORK/build2.out" && echo "== stamp note ok" || { echo "FAIL: stamp note missing"; cat "$WORK/build2.out"; exit 1; }
"$MZ" pkg inspect "$PKG/build/hello-mod.mzx" >"$WORK/inspect.out" 2>&1
rg -q "platform:  linux-aarch64" "$WORK/inspect.out" && echo "== inspect shows stamped platform ok" || { echo "FAIL: inspect platform"; cat "$WORK/inspect.out"; exit 1; }

# keep the stamped container as the foreign one, rebuild the native one
cp "$PKG/build/hello-mod.mzx" "$WORK/hello-mod-linux-aarch64.mzx"
"$MZ" pkg build --format mzx "$PKG" >"$WORK/build3.out" 2>&1 || { echo "FAIL: native rebuild"; cat "$WORK/build3.out"; exit 1; }
cp "$PKG/build/hello-mod.mzx" "$WORK/hello-mod-native.mzx"

# --- A. flat [release.platforms] with native entry -> installs the native artifact
mkdir -p "$WORK/pA"
cat > "$WORK/pA/mozhi.toml" <<EOF
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[release.platforms]
linux-x86_64 = "hello-mod-native.mzx"
linux-aarch64 = "hello-mod-linux-aarch64.mzx"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
add = 2
hello = 0
EOF
cp "$WORK/hello-mod-native.mzx" "$WORK/hello-mod-linux-aarch64.mzx" "$WORK/pA/" 2>/dev/null
"$MZ" i "$WORK/pA" --root "$MOZHI_PACKAGES" >"$WORK/a.out" 2>&1
if rg -q "installed hello-mod 1.0.0" "$WORK/a.out"; then echo "== A: native selection install ok"; else echo "FAIL A:"; cat "$WORK/a.out"; exit 1; fi
"$MZ" pkg list >/dev/null 2>&1
printf 'import hello_mod\necho(hello_mod.add(20, 22))\n' > "$WORK/appA.mz"
(cd "$WORK" && "$MZ" appA.mz 2>&1 | rg -q "^42$") && echo "== A: import works ok" || { echo "FAIL A import"; (cd "$WORK" && "$MZ" appA.mz 2>&1); exit 1; }
"$MZ" uninstall hello-mod >/dev/null 2>&1

# --- B. subtable form, only a foreign platform, no default -> PKG013 fail-closed listing platforms
mkdir -p "$WORK/pB"
cat > "$WORK/pB/mozhi.toml" <<EOF
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[release.platforms.linux-aarch64]
artifact = "hello-mod-linux-aarch64.mzx"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
add = 2
EOF
cp "$WORK/hello-mod-linux-aarch64.mzx" "$WORK/pB/"
"$MZ" i "$WORK/pB" --root "$MOZHI_PACKAGES" >"$WORK/b.out" 2>&1
if rg -q "PKG013" "$WORK/b.out" && rg -q "linux-aarch64 \(hello-mod-linux-aarch64.mzx\)" "$WORK/b.out"; then
  echo "== B: PKG013 fail-closed + platform list ok"
else
  echo "FAIL B:"; cat "$WORK/b.out"; exit 1
fi

# --- C. duplicate platform keys rejected
mkdir -p "$WORK/pC"
cat > "$WORK/pC/mozhi.toml" <<EOF
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[release.platforms]
linux-aarch64 = "hello-mod-linux-aarch64.mzx"
linux-aarch64 = "dup.mzx"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
add = 2
EOF
"$MZ" i "$WORK/pC" --root "$MOZHI_PACKAGES" >"$WORK/c.out" 2>&1
if rg -qi "more than once|PKG002" "$WORK/c.out"; then echo "== C: duplicate platform rejected ok"; else echo "FAIL C:"; cat "$WORK/c.out"; exit 1; fi

# --- D. invalid triple rejected
mkdir -p "$WORK/pD"
sed 's|linux-aarch64 = "hello-mod-linux-aarch64.mzx"|not a triple = "x.mzx"|' "$WORK/pC/mozhi.toml" > "$WORK/pD/mozhi.toml"
rm -f "$WORK/pD/mozhi.toml"; cat > "$WORK/pD/mozhi.toml" <<EOF
[package]
name = "hello-mod"
version = "1.0.0"
type = "library"

[release]
enabled = true
format = "mzx"
install = "binary-only"

[release.platforms]
bad triple! = "hello-mod-native.mzx"

[mzx]
module = "hello_mod"
abi = "1"

[mzx.exports]
add = 2
EOF
"$MZ" i "$WORK/pD" --root "$MOZHI_PACKAGES" >"$WORK/d.out" 2>&1
if rg -q "not a platform triple" "$WORK/d.out"; then echo "== D: invalid triple rejected ok"; else echo "FAIL D:"; cat "$WORK/d.out"; exit 1; fi

echo "SMOKE OK"
