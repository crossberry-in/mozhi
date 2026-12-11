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

Test totals in this tree: `mzx_module_test.sh` **80/80** (incl. §15–18 single-command builds, §19 multi-platform, platform-lie rejection + honest cross-compiled stamping), `pkg_manager_test.py` **32/32**, `pkg_test.sh` **78/78**, `pkg_native_test.sh` **80/80**, `integration_test.sh` **29/29**, `hardening_test.sh` **13/13**, `lang_features_test.sh` **30/30**, Mz-http `module_test.sh` **16/16**.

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

## 2026-12-12 (latest): MZX ABI v2 — dynamic per-request Mozhi callbacks

**RELEASED**: Mozhi **v3.16.0** (runtime, released by CI — mozhi-doc
`releases/latest` resolves v3.16.0, 12 assets, checksum-verified
download smoke-tested: installed the v2 container, dynamic handler
served live HTTP from the released binary) and Mz-http **v1.1.0**
(module, released by CI —
`github.com/crossberry-in/Mz-http/releases/tag/v1.1.0`: both
`mz-http-linux-x86_64.mzx` + `mz-http-linux-aarch64.mzx` with .sha256
sidecars + merged `release-manifest.json` (abi: 2); checksums verified
against the sidecars after download). Both platform CI legs green on
the released code (validation dispatch run 48894068752 + release run
48895307554; the arm64 leg ran the full 31-check suite on real
aarch64 hardware). Local aarch64 cross-verification additionally
performed with an extracted cross-gcc (payload `e_machine=183`,
honest `linux-aarch64` stamp).

Shipped on the runtime and on Mz-http v1.1.0. Design:
`docs/MZX_ABI_V2.md` (audit findings + negotiation + ownership rules).
Runtime docs: MZX_MODULES.md §3.1.

- **Negotiation**: `MZX_ABI_VERSION` stays frozen at 1; new
  `MZX_ABI_LATEST` = 2. Optional `mz_module_init2(const mz_host_api*)`
  receives the host API and its descriptor decides the binding
  (2 = v2 callbacks, 1 = graceful downgrade to v1). Optional
  `mz_module_capabilities()` reports `MZX_CAP_CALLBACKS`.
- **Callbacks**: Mozhi functions passed to v2-bound exports convert to
  `MZ_VALUE_CALLBACK` handles (type 8, `as.i` — zero `mz_value` layout
  change; never sent to v1 bindings; nested functions rejected with a
  precise message). `host->callback_invoke` evaluates the handler under
  the now owner-thread-recursive runtime lock, converts args/return via
  the existing marshaling pair, and returns host-allocated values;
  handler runtime errors surface as `MZ_VALUE_ERROR` (the adapter maps
  them to HTTP 500 and keeps serving). `callback_release` is deferred
  while in flight; the atexit sweep releases leaks after
  `mz_module_shutdown`. Host value constructors copy strings — host and
  module allocators never cross-free.
- **Mz-http v1.1.0**: `on_request(app, handler)` dynamic per-request
  Mozhi handlers (request map {method, path, query, client_ip, headers,
  body} + ctx {request_id, server}; response map {status,
  content_type, body} or a bare string); static routes (v1 surface)
  unchanged and dispatched first; handler replacement releases the old
  handle; `on_request(app, 0)` clears. C core gains a dynamic-handler
  fallback and peer-IP capture. Vendored SDK header refreshed
  (byte-identical). aarch64 cross-verified locally (extracted
  cross-gcc: payload `e_machine=183`, honest `linux-aarch64` stamp,
  container verifies ABI v2) — CI's real arm64 leg re-proves it.
- **Tests**: Mz-http `module_test.sh` grew 16 -> 31 checks (dynamic
  request map/query/client_ip, method visibility, failure→500 + server
  survives + stderr log, replacement cycles + clear→404, nested
  function rejection, 50 repeated requests, 15+15 simultaneous
  dynamic/static requests). The suite's server-pid capture was fixed
  (backgrounded `cd && cmd` made `$!` a subshell — kills missed the
  server and orphans broke subsequent runs). Runtime suites all green
  after the change: mzx_module 80/80, pkg 78/78, pkg_native 80/80,
  integration 29/29, hardening 13/13, lang_features 30/30,
  import_mzx 3/3, app 22/22, ai 21/21.
- Two latent v1-path bugs fixed by the ABI v2 work: the runtime lock
  was non-recursive (a callback that re-entered an export would have
  deadlocked — now owner-thread recursive), and the container-read ABI
  gate compared the informational header stamp against the runtime ABI
  (now gated on MZX_ABI_LATEST; binding remains desc->abi only, so v1
  containers built by newer toolchains keep loading).

## 2026-12-12 (later): fork mozhi-cb/Mz-http-1 unblocked — per-platform kit applied, CI green

- **Fork push access was granted** (branch push verified). The complete
  per-platform kit was applied directly to `mozhi-cb/Mz-http-1` main
  (8d672e9 + e0128ee): self-contained release pipeline (vendored
  `tools/mzx_release_tools.py` + vendored SDK header + checksum-verified
  prebuilt interpreter from mozhi-doc releases), `[release.platforms]`
  manifest with `mz-http-linux-{x86_64,aarch64}.mzx` artifact names,
  module version 1.0.2, `_POSIX_C_SOURCE` strdup fix, per-platform
  artifact names in the test suite, and a validation trigger (pushes to
  `main` and PRs run both build legs; the release job stays tag-gated).
- The old reusable-workflow release.yml (the zero-job private-repo
  call) is gone from the fork. Its two failure runs (2026-12-11) were
  from the old workflow; nothing since.
- **CI validated on real runners**: push-triggered run 48882716304
  built BOTH legs green (ubuntu-latest x86_64 + ubuntu-24.04-arm
  aarch64). The uploaded artifacts were downloaded and verified:
  `mz-http-linux-x86_64.mzx` (payload `e_machine=62`) and
  `mz-http-linux-aarch64.mzx` (payload `e_machine=183`), matching
  `.sha256` sidecars, correct per-platform release-manifest fragments
  (`"platform": "linux-aarch64"` etc.), and both containers pass
  `mz pkg verify` (MZXL v1, ABI v1, mz_http, 9 exports).
- **Remaining one step for the mozhi-cb maintainer**: push the tag —
  the automation token can push branches but the server denies tag
  creation and release/ref creation APIs (403/404) on this repo, so
  the release job (which uses the repo's own Actions token) never
  fired. `git push origin v1.0.2` (tag object already prepared
  locally at e0128ee) fires the pipeline; both build legs re-run and
  the release job publishes both `.mzx` artifacts + sidecars + merged
  `release-manifest.json`. Everything up to that point is verified.
- **Progress-bar `%` report resolved as non-bug**: a pty render test
  of the real `mz_ttyui` renderer (linked from the deployed build)
  shows `[##....................] 10% 760 B/7.6 KB` — the percent sign
  is present since the first 3.15.1 UI commit; the user's terminal
  paste was line-truncated (the same session printed `100% 7.6 KB` on
  the resolving step, which a broken formatter could not produce).
- **`mz --v` / `mz -V` aliases added** (CLI002 on `--v` was the first
  real-world report item): same output as `--version`; usage text
  documents the aliases. Suites green after the change: pkg 78/78,
  integration 29/29, mzx_module 80/80.

## 2026-12-12: upstream Mz-http v1.0.2 — per-platform release live

- Push access to `crossberry-in/Mz-http` was GRANTED (push+admin
  verified 2026-12-12; it was push=False the day before). The Phase F
  work from the fork was applied upstream: module adapter + SDK header
  (84c86ce), single-command build config (58d7bbd), per-platform
  manifest (1b9f184) and the self-contained release pipeline
  (b424dcf..f3d0206).
- **Upstream release v1.0.2 publishes BOTH platform artifacts**: CI
  matrix `ubuntu-latest` + `ubuntu-24.04-arm` built natively and
  published `mz-http-linux-x86_64.mzx` + `mz-http-linux-aarch64.mzx`
  (each with a .sha256 sidecar) plus a merged `release-manifest.json`
  (`{"platforms": {"linux-x86_64": {...}, "linux-aarch64": {...}}}`).
  The arm64 leg exercised the installer selection on real aarch64
  hardware: installed `mz-http-linux-aarch64.mzx`, module tests 16/16.
- End-to-end re-verified on the released v1.0.2 artifacts:
  `mz install @crossberry-in/Mz-http` → platform-selected download →
  sidecar verify → binary-only install (3 files) → `import mz_http` →
  live server export calls (`mz-http 1.0.2 (MZX library module, ABI 1)`).
  The aarch64 container was downloaded and cross-checked
  structurally: embedded triple `linux-aarch64`, payload
  `e_machine = 183 (EM_AARCH64)`.
- **Private-runtime discovery**: `crossberry-in/mozhi` is PRIVATE, and
  GitHub cannot resolve cross-repo reusable-workflow calls into a
  private repo — the reusable `mzx-release.yml` silently produced a
  zero-job failure run for every package repo that called it (this is
  why the fork's releases were published by hand). The Mz-http release
  pipeline is therefore self-contained now: release tools vendored
  (`tools/mzx_release_tools.py`), module compiled against the vendored
  `sdk/include/mzx_abi.h`, and each leg downloads the checksum-verified
  prebuilt interpreter for its native architecture from the public
  mozhi-doc releases. It also caught two latent module bugs before
  shipping: `strdup` undeclared under the Makefile's strict
  `-std=c11` (int-to-pointer assignment — every route allocation would
  have been a truncated pointer) and a block-buffered server banner
  that emptied `server.log` on CI.
- Runtime hardening shipped on mozhi main (rides the next release):
  the container layer cross-checks the payload binary format AND
  machine architecture against the declared platform triple, so a
  lying stamp is rejected with PKG012 by build/verify/inspect/install/
  import (and `pkg build` now deletes the artifact it refuses);
  bare `.`/`..` are accepted as local package paths (PKG001 on
  `mz i .`); `mzx-release.yml` resolves `package_dir` to an absolute
  path. `mzx_module_test.sh` grew to 80 checks (76 -> 80: lie-stamp
  rejection, honest cross stamp when a cross compiler exists, and the
  split lying-vs-honest foreign-platform fixtures covering PKG012 and
  PKG013 separately).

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

1. ~~Upstream publish of Mz-http~~ DONE (2026-12-12): push access
   granted, Phase F applied upstream, v1.0.2 shipped with both
   platform artifacts — `@crossberry-in/Mz-http` is the canonical
   install and works on aarch64 today.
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
3. Multi-platform release manifest — DONE in 3.15.1 (installer
   selection) and DONE upstream in Mz-http v1.0.2 (both artifacts
   published by CI). The FORK `mozhi-cb/Mz-http-1`: the per-platform
   kit is applied and pushed to its main (see 2026-12-12 later); its
   CI validated both legs green with correct per-platform artifacts.
   Remaining: the fork maintainer pushes the prepared `v1.0.2` tag
   (`git push origin v1.0.2`) — the only action the automation token
   cannot perform there (tag creation is denied server-side; branch
   push, CI and the repo-Actions release path all work).
4. Dynamic per-request Mozhi callbacks in the HTTP adapter (the
   built-in `web` module covers dynamic handlers today; MZX ABI v2
   design point).

## Blocked

- Publishing the fork release v1.0.2 needs ONE tag push from the
  `mozhi-cb` account (`git push origin v1.0.2`; the tag object is
  prepared at the fork's main HEAD e0128ee). Everything else on the
  fork is done and verified: push access granted, kit applied, CI
  green on both platform legs, artifacts structurally checked. Until
  the tag lands, `mz install @mozhi-cb/Mz-http-1` on aarch64 keeps
  getting 3.15.1's fail-closed PKG013 with the maintainer fix in the
  help text — the canonical aarch64-working install is
  `@crossberry-in/Mz-http` (v1.0.2).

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
