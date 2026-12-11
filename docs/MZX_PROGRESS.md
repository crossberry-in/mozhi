# MZX Binary Package & Module System — Progress Report

Project: binary-only package distribution for Mozhi
(`mz install @crossberry-in/Mz-http` → `import mz_http`).
Status as of this report; evidence is linked to tests, not claims.

## Completed (implemented + tested)

| Phase | Deliverable | Evidence |
| --- | --- | --- |
| A — Architecture audit | `docs/MZX_ARCHITECTURE_AUDIT.md`: verified MZX 2.0 is a standalone-program container (Rust compiler; decoders reject native payloads by design), import resolver/precedence, package manager internals, no dlopen in tree, Mz-http C core status | audit doc; every claim cites file+line |
| B — MZX module ABI | `interpreter/include/mzx_abi.h` (v1: null/int/float/string/bool/array/map/error; ownership contract; required `mz_module_init`/`mz_value_free`, optional `mz_module_shutdown`); C SDK helpers `docs/templates/mzx_value_helpers.c` | compiled by fixture + Mz-http module |
| B — Container | MZXL/1 container (`interpreter/src/mzx_module.cpp`): deterministic encode, bounded parse, payload+container SHA-256, metadata JSON with declared exports, 64 MiB cap | `tests/mzx_module_test.sh` §2 |
| B — Loader | dlopen loader: platform + ABI + identity checks, ELF/Mach-O pre-magic check, private 0700/0600 module cache (O_EXCL), init-once registry, atexit shutdown, 256 export slots (no core dispatcher changes) | tests §8, §9–13 |
| C — Import integration | both import sites bind containers (plain, `import x from "pkg"`, `from pkg import name`); resolver accepts `.mzx` entries + underscore/hyphen variants; `object_clone(OBJ_BUILTIN)` fn-pointer fix | tests §4–8; `pkg_resolve_test.py` OK |
| D — Manifest | `[release]`/`[build]`/`[mzx]`/`[mzx.exports]` parsed + validated; `valid_entry_path` accepts `.mzx`; `@user/repo` shorthand | `pkg_manager_test.py` 32 OK |
| D — Installer | binary-only install path: manifest-first fetch, release download + SHA-256 sidecar verification, identity/platform validation, exactly 3 installed files, atomic staging, records compatible with `mz list/info/uninstall`; no source fallback in binary-only mode; optional `GITHUB_TOKEN`/`MOZHI_GITHUB_TOKEN` via 0600 curl header file | tests §3, §9–13; live install from GitHub release |
| D — pkg CLI | `mz pkg build --format mzx` (wrap + self-verify), `verify`/`inspect` on `.mzx` files; uninstall fixed for `--root` installs (pre-existing defect) | tests §2, §14 |
| E — CI | reusable `.github/workflows/mzx-release.yml` (validate → toolchain detect → compile → package → verify → binary install + source-leak check → tests → sha256 → release manifest → publish; least-privilege job permissions; v-tag/version agreement) + `scripts/mzx_release_tools.py` | workflow YAML validated; all 9 stages simulated locally (`scripts/ci_dryrun.sh`) on real artifacts |
| Single-command builds | `mz pkg build --format mzx` compiles from the `[build]` manifest section before wrapping: `c`, `cpp`, `rust` (cargo cdylib pickup), `go`, or an explicit `build_command = [...]` argv for any toolchain (Python/Zig/...); single-star source globs, `-I` include dirs, `cc`/`flags`/`output`/`manifest` overrides, `--rebuild` flag; toolchain runs via execvp (no shell) with the package as cwd and only from the explicit developer command; ELF/Mach-O post-check; absolute-path rejection at parse time | `tests/mzx_module_test.sh` §15–§18 (64/64): C globs build + install, C++ module real import, build_command proof file + no-rerun/rebuild semantics, rust/fortran/absolute-path rejections |
| F — Mz-http | MZX adapter `module/mz_http_module.c` (create_server/get/post/listen/stop/drop/route_count/port/version) over the existing C core (+ `mz_http_port`/`mz_http_route_count` accessors), manifest, release workflow, README, 16-check live-HTTP test suite | `Mz-http/tests/module_test.sh` 16 OK |
| F/G — End-to-end proof | `mz install @mozhi-cb/Mz-http-1@v1.0.0` (GitHub Release download, checksum+identity verified, 3 files only) → `import mz_http` → `create_server`/`get`/`listen` → `curl /health` 200 "OK", `/` 200 "Hello from Mozhi" | live run in this sandbox; pinned + unpinned + `--force` paths |

Test totals in this tree: `mzx_module_test.sh` **77/77** (incl. §15–18 single-command builds + §19 multi-platform), `pkg_manager_test.py` **32/32**, `pkg_test.sh` **78/78**, `pkg_native_test.sh` **80/80**, `integration_test.sh` **29/29**, `hardening_test.sh` **13/13**, `lang_features_test.sh` **30/30**, Mz-http `module_test.sh` **16/16**.

## Release 3.15.1 (native-platform installs + realtime install UI)

- First real-world defect report against 3.15.0 fixed: an aarch64
  user (`noxs@ubuntu`, 2026-12-11) got PKG013 (`container was built
  for platform 'linux-x86_64' but this machine is 'linux-aarch64'`)
  because 3.15.0 always downloaded the single published artifact.
- **`[release.platforms]` in mozhi.toml** maps platform triples to
  artifact filenames; the installer downloads the entry matching
  `mzx_platform_id()` (flat table and `[release.platforms.<triple>]`
  subtable forms; duplicates/invalid triples are PKG002; max 32;
  the plain `[release] artifact` stays the single-artifact fallback).
- **Fail-closed platform errors**: a release that declares platforms
  but has no entry for this machine (and no default artifact) aborts
  BEFORE any download with PKG013 naming exactly what is published
  and the maintainer fix; the container header stays the ground
  truth for the final platform check.
- **Realtime install UI** (`interpreter/src/mz_ttyui.cpp`): colored
  icon steps + live `### %` download bar + braille spinner on a TTY;
  stderr-only and a no-op without a TTY, `NO_COLOR`, `TERM=dumb`,
  `MZ_NO_UI=1` or `--json` — scripted output is byte-identical to
  3.15.0 (all suites pass unchanged).
- **`MOZHI_MZX_PLATFORM` cross-build stamp** for `pkg build --format
  mzx` metadata; `pkg build` writes the artifact under the
  `[release.platforms]` name of the stamped platform.
- **mzx-release.yml multi-platform matrix** (`ubuntu-latest` +
  `ubuntu-24.04-arm`): each leg produces the `[release.platforms]`
  artifact for its triple natively, per-platform `.sha256` sidecars,
  merged `release-manifest.json` (`{"platforms": {...}}`); colliding
  filenames across legs fail the release (silent-overwrite hazard).
  Triple computation now matches the runtime (aarch64 stays
  `linux-aarch64`; the old mapping emitted `linux-arm64`).
- Tests: `mzx_module_test.sh` §19 — native selection + import,
  foreign-only PKG013 fail-closed with platform list, duplicate and
  invalid platform entries, stamping + inspect (**77/77**, up from
  64). `pkg_test.sh` 78/78, `pkg_native_test.sh` 80/80 unchanged.

## Release 3.15.0 (single-command builds)

- `mz pkg build --format mzx` compiles from the `[build]` manifest
  section (c / cpp / rust / go / build_command argv) before wrapping —
  one command from sources to a verified container; `--rebuild`
  supported. See MZX_MODULES.md §5 and tests §15–§18 (64/64).
- Version banner `3.15.0` (MOZHI_VERSION), tag `v3.15.0` pushed;
  `tarball-release.yml` dispatched for the multi-platform binaries on
  the public distribution repo (mozhi-doc releases, install.sh
  resolves `releases/latest`).
- First real CI exercise found and fixed two issues:
  `strcasecmp` is not declared on macOS/Windows strict headers
  (portable `mzx_case_eq` now used in mzx_module.cpp), and
  `cpp_migration_test.py` counted translation units stale
  (27 -> 28 for mzx_module.cpp).
- Fork `Mz-http-1` v1.0.1 release rebuilt with the single-command
  pipeline (vendored `sdk/include/mzx_abi.h`); live end-to-end proof
  repeated on 3.15.0: `mz install @mozhi-cb/Mz-http-1` (latest release
  resolution, checksum + identity verified, 3 files in ./.pkg) ->
  `import mz_http` -> real HTTP response.

## Pending

1. **Upstream publish of Mz-http**: the token still has read-only
   access to `crossberry-in/Mz-http` (verified again: push=False on
   2026-12-11). All Phase F work + the v1.0.1 single-command build
   config live on the fork `mozhi-cb/Mz-http-1` (v1.0.1 release
   published) and must be applied upstream by a maintainer (same
   files, drop-in ready). Until then the documented
   `@crossberry-in/Mz-http` install resolves only after upstream
   merges; `@mozhi-cb/Mz-http-1` works today.
2. **CI release for v3.15.0**: dispatched via `release.yml`
   (component=binaries — the pipeline that produced the v3.14.x
   binaries). `tarball-release.yml` was tried first and exposed a
   pre-existing defect in its zig-cc macOS/Windows cross-compile path:
   sqlite3's `<sys/sysctl.h>` pulls BSD types (`u_int`) that strict
   POSIX headers do not define, plus `flock` — unrelated to the MZX
   changes; its publish gate therefore never ran. linux-x86_64,
   linux-arm64, alpine-x86_64 and alpine-arm64 built green on both
   tarball dispatches.
   **v3.15.1 shipped the same way** (2026-12-11): `release.yml`
   component=binaries from tag `v3.15.1` → 12 assets published on
   mozhi-doc (interpreter linux x86_64/arm64, alpine x86_64/arm64,
   macos x86_64/arm64 + tui builds + checksums), `releases/latest`
   resolves v3.15.1, live installer smoke returned `Mozhi 3.15.1`.
3. Multi-platform release manifest (several artifacts per release with
   platform selection) — DONE in 3.15.1: `[release.platforms]` in
   mozhi.toml + installer selection + arm64 CI leg + merged
   `release-manifest.json`. Remaining: a mozhi-cb/Mz-http-1 release
   that publishes both platform artifacts (the token has push=False on
   the fork, verified 2026-12-11; the maintainer adds
   `[release.platforms]` and pushes a tag — the updated
   `mzx-release.yml` then publishes both artifacts automatically).
4. Dynamic per-request Mozhi callbacks in the HTTP adapter (the
   built-in `web` module covers dynamic handlers today; MZX ABI v2
   design point).

## Blocked

- Push to `crossberry-in/Mz-http` and to the fork `mozhi-cb/Mz-http-1`
  (no write permission for the available credentials; push=False
  verified 2026-12-11) — see Pending #1/#3. Until the fork publishes
  per-platform artifacts, `mz install @mozhi-cb/Mz-http-1` on aarch64
  gets 3.15.1's fail-closed PKG013 with the maintainer fix in the help
  text; on x86_64 the install + `import mz_http` run end-to-end
  (re-verified live against the v1.0.0 release on 3.15.1).

## Tested items summary

- Module compilation (real `cc -shared`), packaging, verify/inspect.
- Binary-only install: layout, source exclusion, metadata.json,
  uninstall, re-import after uninstall.
- Real imports: plain / alias / selective / re-import (init-once).
- ABI surface: int, float, string, bool, null, nested arrays, maps,
  errors, arity enforcement, invalid handles, bad ports.
- Rejection paths: tampered payload, truncated container, corrupted
  metadata checksums, ABI 2, foreign platform (install + import),
  MZX 2.0 program artifact, non-shared-library payload, missing
  artifact, release manifest without exports.
- Backward compatibility: source package install/import/uninstall
  unchanged; all pre-existing suites pass.
- Live GitHub-release install of a real compiled artifact.
