# Changelog

All notable changes to the Mozhi programming language will be documented in this file.

## [3.20.0-tera] — 2026-12-28 — Pure-Mozhi ecosystem foundation (experimental prerelease)

Self-hosting roadmap increment toward the tera target (master prompt:
core = pure .mz, external implementations = independent package
repositories, distribution = verified .mzx, registry = MZLib). Experimental
prerelease — `v3.20.0` remains the compatibility baseline and the stable
release; nothing about it changed.

### Added (package ecosystem)

- **Manifest migration (`mzpkg.toml`)**: the tera canonical external
  manifest form, accepted everywhere with full backwards compatibility —
  precedence `mzpkg.toml` > `mozhi.toml` > `mz.toml` > `package.toml` in
  both import-time resolution and the package manager; the loaded form is
  recorded in reports. New `[package] mozhi` version-family constraint
  (unsatisfiable pins are PKG002), `[source] language`, `[targets]
  architectures` (arm64 alias → aarch64, validated), `[registry] publish`
  opt-out honored by publish.
- **16-check verification pipeline** (`mz pkg verify --full`): manifest,
  source parse, dependencies, build (source summary or MZX artifact), MZX
  structure, ABI loadability, container-vs-manifest exports, checksums
  (sha256 sidecar), unit tests (`mz test` re-exec), integration scripts,
  compatibility pin, security scan (symlink escape / 8 MiB cap /
  credential patterns — never executes package content), architecture
  stamp vs `[targets]`, reproducible-build comparison (snapshot-restore,
  advisory unless `--strict`), installation test (clean temp scope +
  import probe), final artifact re-verification, and the MZLib registry
  check. Machine-readable `build/verify-report.json` + `verify-report.md`;
  a failed mandatory check exits 1 and marks the package NOT VERIFIED.
- **`mz pkg publish`**: full pipeline — mandatory verification pass →
  publish bundle (`registry-entry.json` in the exact MZLib package schema,
  checksums, verify report, artifact) → idempotency check (an
  already-published name+version is blocked, never overwritten; a new
  version of a registered name publishes with a warning) → optional
  GitHub release + asset upload (`--repo owner/repo`, standard token
  chain, prerelease releases) → MZLib metadata submission → availability
  re-check → `publish-report.json`. Exit codes: 0 released+registered,
  2 staged (registry publish API missing — see below), 1 blocked.
- **MZLib registry client** (`interpreter/src/mz_mzlib.{h,cpp}`): health,
  search, exact-name lookup, name availability, publish submission
  against `https://mzlib.vercel.app` (`MOZHI_MZLIB_URL` override for
  hermetic tests). `mz search` now queries the live registry (offline →
  note, not error).
- **`mz pkg create` auto-verification**: every created package is
  immediately checked (manifest, sources, registry name availability on
  MZLib) per the tera requirement that package creation verifies
  automatically; `--layout external` scaffolds the tera external-repo
  shape (README, CHANGELOG, examples, verify workflow — no empty native/
  dirs for pure-.mz packages); `--mzpkg` writes the canonical manifest
  form.
- **POST/PUT transport** (`mz_fetch_request`): one curl child per
  request, body via a 0600 temp file, Authorization header still
  GitHub-hosts-only, tokens never in argv/config/output.
- **Tera documentation**: `docs/tera/PHASE0_AUDIT.md` (full source audit:
  443 .mz files; component map; substrate classification),
  `docs/tera/MZLIB_API_NOTES.md` (probed API, documented missing publish
  endpoint, backward-compatible extension contract),
  `docs/tera/TREE_MIGRATION_MAP.md` (audit-based layout mapping — no
  blind moves), `docs/tera/PHASE_STATUS.md` (per-phase honest ledger),
  and the new suite `tests/pkg_publish_test.py` (52 checks against a
  local mock registry reproducing the probed API).

### Fixed

- Scaffold package tests previously called the package's own functions
  without importing it (`mz pkg create` tests now import
  `../src/main.mz` and pass under `mz pkg verify --full` out of the box).
- Version-family comparison accepts prerelease suffixes (`3.20.0-tera`
  satisfies `3.20`/`3.20.0`/`3.20.0-tera`).

### Honest boundaries (not in this build)

- The .mz compiler driver, runtime, and package manager remain bootstrap
  substrate (C++/Rust) — self-hosting phases 4/6/11 are open, documented
  in `docs/tera/PHASE_STATUS.md`.
- The hosted MZLib registry serves no publish endpoint (probed,
  documented); publishing reports "staged" with the metadata bundle
  instead of faking success.
- Tree restructure per master prompt §10 is mapped
  (`docs/tera/TREE_MIGRATION_MAP.md`) but not executed — path moves are
  gated on per-row migration procedure with full test gates.

## [3.20.0] — 2026-12-26 — Native backend optimizer evolution

### Added (native backend, all Pure Mozhi)

- **Optimizer chain O1**: copy propagation, common subexpression
  elimination (version-counter equivalence), dead store elimination (with
  real backward slot liveness) joining the existing fold/strength/DCE.
- **Optimizer chain O2**: global constant propagation as a must-analysis
  with holder-slot tracking (slot rewriting + exact folds, never div/rem)
  and constant-branch threading.
- **Optimizer chain O3**: LICM (header + single-body-block hoisting into
  the preheader, div/rem excluded) and conservative constant-shape loop
  unrolling (main loop `while iv < N-3` body ×4 plus remainder loop
  `while iv < N`, exact for every entry value).
- **Instruction-granular live intervals** and **use-count-weighted spill
  selection** (LIFO free list) in the linear-scan register allocator.
- **Optimization statistics**: per-pass counters (folds, strength,
  copies, cse, stores, global, rewrote, hoisted, unrolled, dead, cfg,
  iters, rollback) in the build summary and JSON artifact.
- `native/opt_evolution.mz` adapter so the selfhost frontend dispatcher
  runs the same evolution chain (v2 memory-opcode modules keep the
  classic chain).

### Fixed

- **Runtime**: `string()`/`int()`/`floor()`/`ceil()`/`round()`/`min()`/
  `max()`/`clamp()` truncated numbers through 32 bits (e.g.
  `string(4294967296)` was `"0"`, `int("4294967296")` was `0`); all
  conversions are now int64-exact. The Mozhi-written interchange writer
  serializes through `string()`, so this corrupted emitted constants.
- **Backend**: `int`-tagged JSON constants beyond the parser's int
  threshold rendered `%g` float text into assembly (SIGFPE on the LCG
  workload); exact rendering plus a new NAT005 refusal for constants with
  no exact decimal text.
- **Backend (x86_64)**: the imm32/movabs decision mishandled negative
  int_str constants.
- **Backend (arm64)**: `movz`/`movk` expansion started at the highest
  nonzero lane, silently dropping lower lanes of any multi-lane constant.
- **Peephole**: the liveness-based dead-assignment pass applied its
  collected removals lowest-index-first, shifting subsequent indices and
  deleting wrong records (labels, ABI-critical mov/loadstr) — exposed by
  the new optimizer shapes; removals are now sorted descending.
- **Unroller**: the main loop's rewritten bound constant shares nothing
  with the remainder loop (fresh slot; the shared-slot version dropped
  the remainder's final iterations).

### Tests

- `tests/native_evolution_test.py`: 33 verified checks — 25 seeded random
  programs × O0–O3 byte-identical to the interpreter, integer boundaries,
  nested loops and recursion, fail-closed refusal (no artifact after
  failed verification), build determinism, ARM64 lane expansion.

### Benchmarks

- `benchmarks/native_evolution.py` extends the verified matrix with
  recursion, arrays and allocation workloads (arrays/allocation native
  rows recorded as unsupported — the scalar MIR profile has no heap
  model) and one rusage profile pass per engine (peak RSS via VmHWM,
  CPU utilization). `benchmarks/results/native-evolution-final-ext/`
  holds the released run: 243 verified engine rows, zero mismatches.
- Release report: `scripts/report/mozhi-3.20-release-report.pdf`,
  generated from the benchmark JSONs; published as a release asset on
  mozhi v3.20.0 and on the mz-docs `report-3.20.0` release.

### Verified results (x86_64, medians; benchmarks/results/native-evolution-*)

- arithmetic 100M: 769.7 ms → 280.6 ms at O3 (2.74x), spills 19 → 13
- lcg 100M: 1644.3 ms → 685.0 ms (2.40x), spills 17 → 12
- calls 100M: 905.3 ms → 562.6 ms (1.61x), spills 27 → 15
- zero output mismatches across all levels and sizes; O0 unchanged;
  interpreter, bytecode VM, MZX format and public APIs unchanged.
  Details: docs/NATIVE_OPTIMIZATION.md.

### Distribution (v3.20.0 binaries)

- `interpreter/include/mz_version.h` bumped 3.18.0 -> 3.20.0: the
  interpreter was the one binary whose user-visible banner still said
  3.18.0 (CLI, `--version`, AI User-Agent, pkg manifest generator) while
  the release tag moved to 3.20.0. `mz --version` now prints
  `Mozhi 3.20.0`; the Rust workspace stays at its pinned 3.12.0 labels
  (legacy gates read them).
- Official binary release pipeline (`.github/workflows/release.yml`)
  rebuilt around verified execution: Linux x86_64/ARM64 (glibc) and
  Alpine x86_64/ARM64 (static musl) build AND run their test suites on
  native runners; macOS Intel/Apple Silicon and Android ARM64/x86_64
  are cross-builds (zig / NDK r27d, dynamic PIE, API 24) recorded as
  build-verified only — GitHub runners provide no macOS jobs at all
  for this repository and neither KVM nor a cross-arch Android
  emulator, so their execution must be verified on real hardware after
  install (`mz --version`). Every target publishes a JSON test report
  with its honest verification level; a release is only cut when all
  build and manifest jobs pass.
- Native-backend differential in CI uses the verified scalar-native
  envelope (int64 products below 2^53, matching
  `benchmarks/native_lcg.py`) and cross-checks against an independent
  O(log N) oracle. LCG intermediates beyond 2^53 differ from the
  interpreter because interpreter arithmetic is double-based there —
  a documented interpreter limitation, not a backend bug.
- Windows remains unpublished (interpreter sources still require POSIX
  pthread + sys/wait.h — zig mingw lacks winpthreads headers and mingw
  lacks sys/wait.h; port pending). FreeBSD and Linux RISC-V64 remain
  unsupported pending verified runtimes. WebAssembly is distributed
  separately via the mozhi-wasm SDK pipeline.
- `interpreter-tests.yml` push trigger repaired (`branches: ain]` was
  a mangled `[main]` literal and never matched correctly).

## [3.19.1] — 2026-12-25 — WASM SDK packaging fix

### Fixed (wasm SDK)

- **SHA256SUMS consistency on the distribution repo**: the mozhi-wasm sync
  pipeline now regenerates SHA256SUMS *after* rewriting the pinned-CDN URL
  comments, so the checksums always describe exactly the files served at the
  release tag. (v3.19.0's sums file may serve stale from jsDelivr for a
  grace period because tags are immutable there once resolved — v3.19.1 is
  the clean, fully verified release of the 3.19.0 feature set.)

## [3.19.0] — 2026-12-25 — WASM SDK: UMD entry, diagnostics, panic-safe results

### Added (wasm SDK `@crossberry/mozhi-wasm`)

- **CommonJS / UMD-style entry** (`dist/mozhi.js`): the classic script entry now
  also exports `{ MozhiReady, create }` via `module.exports` under Node.js >= 18
  (asset base resolves from `__dirname`). Browser behavior is unchanged.
- **`Mozhi.version` static** on the runtime facade, matching the SDK release
  the module was stamped with.
- **`mz.diagnostics()`** on every runtime instance (main thread and worker):
  reports the WASM binary version, SDK version, worker status, linear memory
  size (bytes / 64 KiB pages) and the present `mz_*` ABI exports.
  New worker protocol op `diagnostics` (older workers fall back gracefully).
- **`runFile()` filesystem paths in Node.js**: bare paths are read via
  `node:fs/promises`; http(s)/data URLs keep using fetch on every host.
- **Structured panic handling**: a WASM trap no longer escapes as an exception;
  `run()` / `runFile()` return the standard failure shape
  `{ ok:false, stdout:"", error:"[mozhi] wasm trap: …", value:null, exitCode:-1 }`
  on both the main thread and in workers.
- **New tests**: CommonJS loading, multiple runtime instances (isolation),
  memory stress (500+ runs, loadPackage/reset cycles), TypeScript declaration
  structure, CDN asset verification (HTTP 200 + SHA-256 against SHA256SUMS).
- **build.sh hardening**: dependency validation with actionable errors,
  package.json/Cargo.toml version-sync gate, artifact validation (presence,
  non-empty, WASM magic bytes, version stamp), optional `--clean`.

### Changed (wasm SDK)

- `sdk.createFromCDN()` / `CDN_BASE_TEMPLATE` now pin the primary distribution
  host `cdn.jsdelivr.net/gh/crossberry-in/mozhi-wasm@<tag>/dist/`; the legacy
  mirror path is preserved as `CDN_BASE_LEGACY` and via `cdnBase` overrides.
  Both hosts serve identical release content.
- TypeScript definitions document `MozhiDiagnostics`, the trap behavior and
  the Node.js `runFile` path support.

### Unchanged

- The `mz` CLI, `install.sh` (mz-docs), the wasm ABI (mz_alloc/mz_free/mz_run/
  mz_result/mz_add_module/mz_reset/mz_version) and all existing public APIs —
  3.19.0 is fully backward compatible with 3.18.x.

## [3.18.0] — 2026-12-16 — Live Development Ecosystem

### Added

- **Live Development runtime** (`mz dev <file>` / `mz run <file> --watch`):
  the program executes as a child process of the same interpreter binary,
  output streams live (stdout/stderr forwarded the moment bytes arrive,
  never buffered until exit), and every generation carries an ID so late
  output from a cancelled run can never be attributed to the next one.
  The watcher survives failures, nonzero exits and crashes; Ctrl+C/SIGTERM
  tear down the child's whole process group (TERM, 700 ms grace, KILL,
  reaped) and exit 130 cleanly. New modules: `mz_watch`, `mz_reload`,
  `mz_output`, `mz_live`, `mz_diff` (all native C++17, no new dependencies).
- **Native file watcher** (`mz_watch`): Linux inotify (every watched file
  also registers its parent directory, so writes, editor atomic saves
  (write-temp-then-rename) and deletes arrive event-driven) with a
  portable millisecond-resolution scan fallback (`MZ_WATCH_FORCE_POLL=1`
  or non-Linux platforms). Recursive directory watching, create/modify/
  delete/rename events, rename pairing, resource caps (512 dirs / 8192
  files) and an ignore list for build artifacts and editor scratch files.
- **Trailing-edge debounce + coalescing** (250 ms default, `--debounce-ms`):
  rapid successive saves collapse into one restart and the LAST saved
  content always executes (deferred emission — changes are never dropped).
  Editor save storms, atomic replacement and same-second writes
  (nanosecond `st_mtim` comparison) are handled; writing identical bytes
  back never restarts (content-hash check).
- **File stability validation** (`--stable-ms`, default 150): size + mtime
  + inode must be unchanged across the window before a restart — partially
  written files never execute.
- **Live diagnostics**: each generation's diagnostics are captured from the
  child's structured diagnostics engine (codes, file:line:col, caret,
  help), shown in the live DIAGNOSTICS panel, deduplicated across runs
  ("N diagnostic(s), unchanged from previous run") and preserved until the
  next run replaces them. Runtime errors keep the watcher alive.
- **Interactive terminal UI** on stderr (stdout stays pipe-friendly):
  status block with FILE / STATUS / WATCH / PID / RUN TIME / RESTARTS,
  LIVE OUTPUT section and DIAGNOSTICS panel. Colors follow the 3.17
  palette and every existing gate (`NO_COLOR`, `TERM=dumb`, non-TTY,
  `MZ_NO_UI`, UTF-8/ASCII icons). `--no-ui` prints plain status lines;
  `--verbose` adds watcher events.
- **Git-style live diff** (`mz_diff`): line-based Myers diff with
  prefix/suffix trimming, bounded edit-distance trace, modified block
  detection, added/removed counts, colored rendering (green added, red
  removed, yellow modified, gray context) and a coarse-block fallback for
  oversized inputs. Every accepted change stores the pre-change content
  under `$MOZHI_HOME/live/`, so `mz diff <file>` shows the change the last
  restart applied even after the session ends. Base resolution: explicit
  `--base` -> last live-run snapshot -> `git show HEAD:<file>` -> empty;
  `mz diff` without a file diffs the git working tree; `--stat` prints
  per-file summaries; git is always spawned with an argv array (no shell
  construction).
- **Editor integration protocol** (`mz dev --protocol`, schema
  `mozhi.live.v1`): JSON-lines events on stdout (`live.started`,
  `run.started`, `run.output`, `diff.update`, `run.diagnostics`,
  `run.finished`, `watch.event`, `live.clear`, `live.stopped`) and JSON
  commands on stdin (`clear`, `restart`, `stop`). In protocol mode the
  child runs with `--json` and its raw streams are never mixed into the
  event stream. Documented in `docs/LIVE_DEV.md` section 8; complements
  the existing `language-server/` (which keeps owning editor diagnostics).
- **`.mzx` live execution**: an MZX target (extension or `MZX0` magic)
  runs through `MOZHI_MZX_RUNNER=<path>` (`<runner> <file> [args...]`,
  argv array, exit-code passthrough) with full watch/restart/streaming;
  without a runner a new structured diagnostic `MZDV001` (registered in
  the code registry, Error Intelligence knowledge base and `mz explain`)
  reports the missing capability honestly — nothing unverified is ever
  executed.
- **Tests**: `tests/live_dev_test.py` (19 tests in the `make test` gate)
  covering initial .mz/.mzx execution, restart-on-change,
  unchanged-content suppression, rapid-save coalescing, syntax/runtime
  diagnostics with source positions, stdout streaming, Ctrl+C with
  child-group teardown and orphan checks, watcher recovery across
  deletion, dependency watching, git and standalone diffs, diff stat,
  color gating (NO_COLOR / TERM=dumb / non-TTY), the MZX runner contract
  and the editor protocol. The suite also passes against the ASan/UBSan
  build (`make debug`).
- **Benchmarks**: `tests/live_bench.py` measures startup vs `mz run`,
  time-to-first-output, save-to-next-generation latency, watcher idle
  CPU, peak RSS, rapid-save coalescing and diff performance (measured
  values in `docs/LIVE_DEV.md` section 10).

### Changed

- `mozhi dev <file>` (with a file argument) now uses the live runtime;
  the no-argument project form keeps the 3.17 in-process web-reload
  behavior unchanged. `mozhi run <file> --watch` shares the same engine.
- `make test` runs the live-development suite; the cpp-migration
  translation-unit count guard moves 32 -> 37 (five new live-runtime
  modules).
- npm package version re-aligned to the interpreter version (3.16.4 ->
  3.18.0; the 3.13 alignment policy had drifted upstream).

### Documentation

- New `docs/LIVE_DEV.md`: commands, execution model, watcher
  architecture, hot-reload lifecycle, diagnostics, diff engine, terminal
  UI, editor protocol (JSON-lines schema), `.mzx` runner contract,
  measured benchmarks, configuration, platform notes, limitations and
  troubleshooting.

## [3.17.0] — MZX package manager: native fast path + terminal UI

### Package manager (interpreter CLI / MZX binary)

- New shared HTTP layer `mz_fetch` (interpreter/src/mz_fetch.cpp): ONE
  curl-based implementation for the registry manager AND the installer —
  identical GitHub token handling (env chain + 0600 auth.json), timeouts,
  size caps, progress rendering and caching everywhere.
- Fast installation (spec: fewer requests, no unnecessary downloads):
  - Manifests (`mozhi.toml`) and latest-release metadata are fetched
    cache-first with a 15-minute TTL (`$MOZHI_HOME/cache/http/`); warm
    installs resolve with ZERO HTTP requests. `mz update` bypasses the
    release cache so version bumps are seen immediately.
  - Verified artifact content cache (`$MOZHI_HOME/cache/artifacts/`,
    keyed by slug@tag + artifact): warm reinstalls/re-downloads of the
    same artifact re-verify from the cached sidecar + file hash instead
    of re-downloading; checksum mismatches evict the poisoned entry.
  - Cold downloads fetch the artifact and its `.sha256` sidecar in
    PARALLEL (independent read-only transfers, sequential fallback);
    the interactive progress bar uses release asset sizes when known,
    dropping the HEAD probe round trip.
- Security unchanged and mandatory: SHA-256 sidecar verification, MZX
  container identity (name/version), platform triple and ABI ceiling
  checks all run on every install — including warm-cache installs.
- Registry manager: manifest caches are now TTL-fresh (resolve/search do
  zero requests while caches are young); `mz i rg update` forces a
  refresh. Fixed: the default-registry cache is now actually persisted
  (its parent directory was never created), so offline installs/searches
  work after the first successful update.
- `mz update <lib>` now updates ledger-recorded single-file registry
  libraries (re-resolve + reinstall), matching `mz uninstall` parity.
- Terminal UI (TTY-gated, NO_COLOR / TERM=dumb / MZ_NO_UI / CI-safe as
  before): live download speed + ETA on the progress bar (rolling 400 ms
  window, never blocks the transfer), install summary panel
  ("Mozhi Package Manager / ◆ Registry / ◆ Package / ◆ Version /
  ◆ Platform"), animated SHA-256 verification step, and a green
  "Installation completed successfully." banner. Non-TTY output is
  byte-identical plain text.
- `MOZHI_GH_DOWNLOAD` env override for the release download base (next to
  the existing MOZHI_GH_API / MOZHI_GH_RAW), for hermetic tests and
  proxies. `MZ_PKG_NO_CACHE=1` restores the 3.16.x network-first behavior
  (benchmark escape hatch).

### Tests + benchmarks

- New `tests/pkg_fast_test.sh` (wired into `make test`): 58 hermetic
  assertions via the mock server — registry add/list/update/remove/search,
  relative-source installs, release-tag zip installs, explicit-tag and
  latest-resolution binary installs, checksum-mismatch rejection with
  cache non-poisoning, foreign-platform (PKG013) and impossible-ABI
  rejection, duplicate/force installs, offline warm-cache installs,
  private-registry auth (env + auth.json, token-leak checks), zero-ANSI
  non-TTY output, pty animation with NO_COLOR/MZ_NO_UI suppression, and
  interrupted-download rollback with a fake partial-transfer curl.
- New `tests/pkg_bench.py`: cold/warm x small/large install benchmark with
  HTTP request counts (mock request log) and peak child RSS. Warm optimized
  installs perform 0 requests (legacy: 9) and finish ~2-5x faster on the
  small package; large warm installs are I/O-bound by design.

### Fixed

- Fortified `realpath` abort: `mzx_module_load` used a 1024-byte resolved-
  path buffer; glibc's `__realpath_chk` (Ubuntu's default
  `_FORTIFY_SOURCE=3` g++) aborts unconditionally for buffers smaller than
  PATH_MAX, so EVERY native-module import died with "buffer overflow
  detected" on ubuntu-24.04 CI runners (mzx_module 69/11). Buffer is now
  PATH_MAX; clang/non-fortify builds were unaffected.
- `tests/speed_regression_test.py` relative mz/py guard: re-measure
  (best-of-3 medians) before failing — shared-runner noise no longer trips
  the `strings` workload guard on ubuntu-24.04-arm.

## [Unreleased] — interpreter performance round

### Performance (interpreted `mz run`, measured on the dev container, verified loop 1..1,000,000)

- Identifier interning: identifier token literals are interned process-wide
  (`token_create` + `mz_intern`), and every scope lookup now tests interned
  pointers before falling back to `strcmp` (`env_get`, `env_assign`,
  `env_get_local`, `env_update`, `env_set`). Intern table widened to 1024
  FNV-1a buckets.
- Guarded hot-path accelerators in the evaluator, each falling back to the
  generic evaluator (same semantics, same diagnostics) on any deviation:
  fused `IDENT = (IDENT|INT) OP (IDENT|INT)` int assignment with overflow
  promotion preserved; inline operand reads for identifiers and int/float
  literals in `eval_infix`; int64 loop-guard fast evaluation for
  `while`/`for` conditions of the shape `IDENT cmp IDENT|INT` (borrowed
  references, no boolean shells).
- Makefile default optimized from `-O2` to `-O3`.
- Assembly hot-op backend wired for real: `interpreter/native/fast_ops.S`
  now covers x86_64 AND AArch64 Linux, implements the comparison primitives
  the evaluator calls (`fast_int_lt/le/gt/ge/eq/ne`) plus wrap-only
  arithmetic, `div`/`mod` with a 0-on-degenerate-input contract, and
  NULL-safe `fast_string_eq`; wired into `loop_guard_eval` and the generic
  int comparison path through `include/fast_ops.h` with portable C
  fallbacks (`MZ_NO_ASM_OPS=1` forces fallbacks). The broken `fast_strlen`
  from the original file was removed. Measured effect on the loop workload:
  within noise (the compiler already emits single-instruction comparisons);
  kept as a tested, parity-proven component and extension point.
- New parity gate `tests/asm_ops_test.py` (wired into `make test`): asserts
  every assembly primitive against the C fallbacks across an edge-value
  grid (INT64_MIN, ±1, overflow pairs, wrap semantics) in both backend modes.

Net effect: loop1m 104.0 -> 56.0 ms (1.85x), loop10m 984.7 -> 543.0 ms on
the same machine; ~2.5x faster than CPython on identical hardware. Compiled
C stays far ahead of any interpreter — for compiled-code speed use
`mz build --mode native`.

### Benchmarks

- Added `benchmarks/polyglot/`: the checksum-verified Mozhi/Python/C/Rust
  end-to-end loop benchmark as a repo tool (`run_bench.py`, matplotlib
  chart, CSV output; rustc optional locally, always present on CI), plus a
  committed snapshot of the optimization round with methodology notes
  (`results-2026-12-12-optimized/`).
- `runtime-performance.yml` gained a `polyglot-benchmark` job on
  `ubuntu-24.04` and `ubuntu-24.04-arm` that builds the interpreter, runs
  the assembly parity gate, produces the four-language chart from a real
  run and uploads CSV+PNG artifacts.

### Round 2: exact integer pow, speed regression suite, asm harness

- Integer `**` now computes exact int64 exponentiation with overflow
  detection (`fast_pow_ov`) on the generic int fast path instead of calling
  libm `pow()` in double math; overflow, negative exponents and the
  historical window keep the documented double path, so results are
  unchanged (verified for `2**63`, `(-2)**63 = INT64_MIN`, `(-2)**64`,
  `INT64_MIN**2/3`, `0**0`).
- `bench/pow_int.{mz,py}` workload added to `bench/run_bench.sh` (exercises
  the pow path; local median mz 4.1 ms vs python3 15.2 ms, ratio 0.27).
- `tests/speed_regression_test.py` (`make -C interpreter test-speed`, also in
  `make test`): verified-workload speed regression guards (mz/py ratio <=
  1.25, <= 300 ms absolute), `**` semantics checks, and a `fast_pow_ov`
  link-presence check on x86_64/aarch64 builds.
- `bench/fast_ops_harness.c` (`make -C interpreter test-fastops`, also in
  `make test`): differential harness cross-checking every backend against a
  naive reference over a 61x64 base/exponent grid plus fixed edge cases;
  runs the real x86_64 assembly locally and the real aarch64 assembly on the
  CI arm64 runner.
---

## [3.16.4] — 2026-12-15 — Native `mz i rg` (registry manager in the interpreter CLI)

The 3.16.1 registry manager previously lived only in the npm launcher; the
binaries installed by install.sh rejected `mz i rg add <user>/<repo>` with
PKG001 (the command the docs and the demo registry tell people to run first).
3.16.4 ports the full registry manager into the interpreter binary, so the
install.sh channel and the npm launcher now behave identically.

- Registry manager in the native CLI (`interpreter/src/mz_rg.cpp`): the same
  command surface, config format and RGxxxx error codes as the npm launcher —
  `mz i rg` / `mz rg` help + configured registries, `mz i rg add <spec>` /
  `mz add rg <spec>` (GitHub `<user>/<repo>`, `https://...` URL, local
  `./directory`; `--branch`, `--path`, `--name`), `mz i rg list|ls`,
  `mz i rg remove <name> [--force]` (RG4001 safe-removal check),
  `mz i rg update [name]`, `mz i rg search <pkg>`. Shared storage with the
  npm launcher: `~/.mozhi/registries.json` (mode 0600), manifest caches under
  `~/.mozhi/cache/registries/`, token resolution
  `$GITHUB_TOKEN -> $MOZHI_GH_TOKEN -> $GH_TOKEN -> $MOZHI_GITHUB_TOKEN ->
  ~/.mozhi/auth.json` (attached only to GitHub raw/api endpoints, never
  printed, never persisted into any repo).
- Bare-name installs in the native CLI: `mz install <pkg>` resolves through
  the default registry index and every added registry (fresh manifests
  first, cached copies offline, `(cache)` annotation). Registry-relative
  entries install as single-file libs into `~/.mozhi/libs/` with a
  `.mozhi-libs.json` ledger; release-tag entries download
  `<name>.mz.pkg.zip` from the release, verify it against
  `checksums-sha256.txt` when the release carries one, and install through
  the standard package flow (records, `mozhi.lock`, dependency recursion).
- Native ZIP reader (`interpreter/src/mz_zip.cpp`): dependency-free,
  central-directory-driven extraction of store (method 0) and deflate
  (method 8) entries with CRC-32 verification, ZIP64 rejected, and npm
  parity budgets (4096 entries, 64 MiB/file, 128 MiB total) plus the same
  entry-name safety rules (no absolute paths, drive letters, `..` or NUL).
  `mz install ./pkg.mz.pkg.zip` accepts local zip archives and extraction
  failures now render a PKG002 diagnostic instead of failing silently.
- Package-name rule aligned with the npm launcher (npm NAME_RE
  `^[A-Za-z_][A-Za-z0-9_-]*$`): uppercase registry packages like the demo
  `Random` install in the native CLI too (previously lowercase-only).
- RG1001-RG4001 registered in the error engine: `mz explain RG3001`,
  docs URLs and the `--json` diagnostics all carry the new codes.
- Registry manager in `mozhi help`; `mz add rg <spec>` routes with npm
  parity (a subcommand word routes as that subcommand, anything else is an
  implicit `rg add`).
- Tests: `tests/rg_native_test.sh` (56 checks — the five rg_test.sh
  categories plus deflate/stored release installs, checksum-mismatch,
  asset-less releases, traversal-zip rejection and local `.zip` archives;
  offline against the extended `tests/rg_mock_server.py`, which now also
  serves GitHub-style releases/assets) and `tests/rg_acceptance_native.sh`
  (11 live checks: the six documented acceptance commands against
  `mozhi-cb/mzpkg`, including import + run of the installed package).
  Regression: rg_test.sh 36, pkg_test.sh 78, mz_alias 12, runurl 9, all
  green.
- Version 3.16.4 (MOZHI_VERSION + npm/package.json).

## [3.16.1] — 2026-12-15 — Multi-registry manager (`mz i rg`) + `mz run <url>` online execution

### Added — registry manager (`npm/lib/rg.js`, new)

- `mz i rg` (and short forms `mz rg <sub>`, `mz add rg <user>/<repo>`): manage
  additional package registries next to the default mozhi-doc registry.
  Subcommands: bare/help (shows usage **and** the configured registries),
  `add <user>/<repo>|https://…|./dir [--branch b] [--path sub/dir] [--name n]`,
  `list`, `remove <name> [--force]`, `update [name]`, `search <pkg>`.
- Registries are GitHub-hosted (`mozhi-registry.json` at the repo root or
  `--path`), plain URLs, or local directories; config persists in
  `~/.mozhi/registries.json` (mode 0600) and manifests are cached under
  `~/.mozhi/cache/registries/` so installs and searches keep working offline
  after `rg update`.
- Private registry auth reads the GitHub token from `$GITHUB_TOKEN` /
  `$MOZHI_GH_TOKEN` / `$GH_TOKEN` or `~/.mozhi/auth.json` (chmod 600); tokens
  are never written to source, config or commits, and never printed.
- Manifest validation (`validateManifest`): JSON shape, package-name regex,
  version/versions presence, distribution info, duplicate names — failures
  carry `mz: error RGxxxx:` codes with remediation hints (RG1001 usage,
  RG1002 duplicate, RG1003 unknown registry, RG2001 network, RG2002 invalid
  JSON, RG2003 schema, RG2004 missing manifest, RG3001 auth, RG4001 unsafe
  removal).
- `mz install <pkg>` resolves the default registry first, then every added
  registry in order; NxMirror stays the last-resort fallback.
- Registry-relative packages ("rg inside relative pkg"): entries whose
  `source`/`install` point inside the registry itself are served from that
  registry (raw/API with token for private repos, local file, or URL) and
  recorded in the libs ledger, so `mz uninstall` and the `rg remove` safety
  check know about them. Release-tag packages (`repo` + `tag`) install via
  the existing GitHub release flow with checksum verification.

### Added — `mz run <url>` (`npm/lib/runurl.js`, new)

- `mz run "https://example.com/test.mzx"` streams a remote `.mz`/`.mzx` file
  to a private temp copy in chunked writes (constant memory, **no download
  size cap** — any file size), hands it to the interpreter, then removes the
  copy. Local files keep the plain interpreter passthrough.
- Error codes RUN1001 (usage), RUN1002 (interpreter missing), RUN2001
  (network), RUN2002 (HTTP status), RUN2003 (empty body).

### Changed

- MZX file budget raised 16 MiB → **1 GiB** (`compiler/mzx/src/lib.rs`
  `MAX_FILE`; all format length fields are u32) — matching updates in the
  Node/Rust/Python binding engine-input caps and the affected docs, so large
  MZX modules can be built, released via tags and run with `mz run <url>`.
- `npm/bin/mozhi.js`: `i` and `rg` join the launcher command set; the
  interpreter passthrough honors `$MOZHI_BIN` (same rule as `mz pkg test`).

### Fixed

- `pkgman.findReleaseChecksum` called an undefined `downloadAsset` — any
  release carrying a `checksums-sha256.txt` asset failed to install with
  `downloadAsset is not defined`. Now `gh.downloadAsset`.
- `mz list` now attributes libs-ledger installs to their registry
  (`registry mzpkg · <source>`), and `mz i rg remove` refuses (RG4001) while
  packages from the registry are still installed.

### Demo registry

- `mozhi-cb/mzpkg` is the official demo registry (manifest with the
  release-tag package `Random` v1.0.0 and the relative package `hello`, a
  `mz run <url>` demo target under `demo/hello.mz`, and a workflow that
  validates the manifest, self-tests `rg add` + relative-package
  install/uninstall, and auto-packages `pkgs/*` into release assets on tag
  push). Try it: `mz i rg add mozhi-cb/mzpkg && mz i rg search Random`.

### Tests

- `tests/rg_test.sh` (36 checks): success / failure / corrupted metadata /
  network errors / private repositories, fully offline against
  `tests/rg_mock_server.py`.
- `tests/runurl_test.sh` (9 checks): 24 MiB byte-exact streaming run, arg
  passthrough, temp cleanup, HTTP/network/usage error codes, local
  passthrough.
- `tests/rg_acceptance.sh` (10 checks, live network): the six acceptance
  commands against `mozhi-cb/mzpkg` plus install/uninstall of both
  distribution styles.

---

## [3.16.0] — 2026-12-12 — MZX ABI v2 (dynamic Mozhi callbacks) — 2026-12-12 — MZX ABI v2 (dynamic Mozhi callbacks)

### Added

- MZX ABI v2 behind an explicit compatibility boundary: optional
  `mz_module_init2(const mz_host_api*)` negotiation (v2 bind or
  graceful v1 downgrade), `MZ_VALUE_CALLBACK` handles for Mozhi
  functions passed to v2-bound exports, `mz_host_api` with host-owned
  value constructors, `callback_invoke`/`callback_release` and
  request scopes; optional `mz_module_capabilities()` (`MZX_CAP_CALLBACKS`).
- `[mzx] abi = "2"` manifest stamp; container header ABI stamp tracks
  the build tool's ABI level (informational).
- Design + reference docs: `docs/MZX_ABI_V2.md`, MZX_MODULES.md §3.1.

### Fixed

- Runtime lock is now owner-thread recursive (callback → export →
  nested callback chains no longer deadlock; the builtin web module
  benefits too).
- Future-ABI containers are rejected with an actionable message; v1
  containers built by newer toolchains keep loading.

### Compatibility

- ABI v1 modules and containers are unchanged and fully supported.
- A v2 module on a pre-3.16 runtime fails with PKG013 "update Mozhi".

# Changelog

All notable changes to the Mozhi programming language will be documented in this file.

---

## [3.15.1] — 2026-12-11 — Native-platform MZX installs + realtime install UI

Fixes the first real-world defect report against 3.15.0 (aarch64 user
`noxs@ubuntu`): `mz install @user/repo` on a non-x86_64 machine downloaded
the single published artifact, which failed the container platform check
with `PKG013: container was built for platform 'linux-x86_64' but this
machine is 'linux-aarch64'`.

### Fixed

- **Native-platform artifact selection** (`mz install` / `mz i` /
  `mz pkg install`): releases can now declare per-platform artifacts in
  `mozhi.toml` and the installer downloads the one built for THIS machine:

  ```toml
  [release.platforms]
  linux-x86_64  = "mz-http-linux-x86_64.mzx"
  linux-aarch64 = "mz-http-linux-aarch64.mzx"
  ```

  Both a flat table and `[release.platforms.<triple>]` subtables with
  `artifact = "..."` are accepted (duplicates and invalid triples are
  PKG002; at most 32 platforms). The plain `[release] artifact` keeps
  working unchanged for single-artifact (3.15.0-style) releases.
- **Fail-closed platform errors**: when the release declares platforms but
  none matches this machine and no default artifact exists, the install
  aborts BEFORE any download with PKG013 listing exactly what IS
  published (e.g. `declares: linux-x86_64 (mz-http.mzx)`) plus the
  maintainer fix. When a foreign-platform container still slips through
  (stale default artifact), the PKG013 help now names the declared
  platforms instead of a generic pointer.
- **mzx-release workflow builds on arm64 too**: the reusable MZX release
  workflow now runs a matrix on `ubuntu-latest` + `ubuntu-24.04-arm`,
  each leg producing the `[release.platforms]` artifact for its triple,
  with per-platform `.sha256` sidecars and a merged
  `release-manifest.json` (`{"platforms": {...}}`). Two legs that would
  publish the SAME filename fail the release (silent overwrite hazard)
  with guidance to add `[release.platforms]`.
- Workflow platform triple computation matched the runtime
  (`aarch64` stays `linux-aarch64`; only `amd64` normalizes to
  `x86_64`) — the old mapping produced `linux-arm64`, a triple the
  runtime never emits.

### Added

- **Realtime install UI** (`interpreter/src/mz_ttyui.cpp`, new): on a TTY,
  binary installs now show colored icon steps and a live download bar —
  `⬇ mz-http-1-linux-aarch64.mzx  [############--------]  55%  9.0/16.5 MB`
  with `✓` verification steps and a braille spinner when the download
  size is unknown. Every UI line goes to stderr and EVERY entry point is
  a no-op unless stderr is a TTY — redirected output, CI logs, scripts
  and tests see byte-identical output to 3.15.0. `NO_COLOR`, `TERM=dumb`,
  `MZ_NO_UI=1` and `--json` mode disable it (ASCII icon fallback for
  non-UTF-8 locales).
- **`MOZHI_MZX_PLATFORM` cross-build stamp**: `mz pkg build --format mzx`
  records the local platform by default; the env var overrides the STAMP
  for cross-built metadata (the payload must really target that platform
  — every install/import check fails closed on a lie, and `pkg inspect`
  shows the stamped triple). `pkg build` also writes the artifact under
  the `[release.platforms]` name of the stamped platform, so one command
  per CI platform produces exactly the filenames the installer expects.

### Tests

- `tests/mzx_module_test.sh` §19: native-platform selection + import,
  foreign-only release PKG013 fail-closed with the published-platform
  list, duplicate/invalid `[release.platforms]` entries, cross-build
  stamping + inspect (77 checks total, up from 64).

## [3.15.0] — 2026-12-10 — Single-command MZX builds + release pipeline

First full MZX module release pipeline: `mz pkg build --format mzx`
compiles `[build]` sources (c, cpp, rust, go, or `build_command`) and
wraps the library into a verified MZXL container; the reusable
`mzx-release.yml` workflow publishes releases with `.sha256` sidecars
and a release manifest; `mz install` installs binary-only (manifest +
`.mzx` + `metadata.json`, no source, no compiler toolchain) and `import`
binds the module through ABI v1. Documented in
[docs/MZX_MODULES.md](docs/MZX_MODULES.md).

## [3.14.1] — 2026-12-09 — Package manager defect repair (Phase A)

Fixes the PKG002 defect class reported against 3.14.0: `mz update <name>`
and `mz install -g github:<user>/<repo>` failed with
`PKG002: no mozhi.toml manifest found` whenever the git cache directory
existed but was not a usable clone. Root cause analysis, evidence matrix
and design notes: [docs/PKG002_ROOT_CAUSE.md](docs/PKG002_ROOT_CAUSE.md).

### Fixed

- **Shared cache validation + repair** (`fetch_to_cache`): a cache entry
  is now used only when git resolves its HEAD and the entry is a non-bare
  clone with a checked-out worktree. Degraded states — partially
  initialized directory, empty directory, bare clone, snapshot without
  `.git`, even a regular file at the cache path — are repaired by
  re-cloning that entry only. This makes install, global install and
  update share one self-healing cache path (previously only update
  "worked", by deleting the whole cache).
- **Targeted cache invalidation** (`mz update`): update now removes only
  the affected source's own cache entry instead of deleting every cache
  entry, so unrelated packages' caches and offline re-installs survive an
  update (spec requirement: cache repair must not delete unrelated data).
- **Commit pinning for local installs**: installing from a local git
  repository now records the resolved commit SHA in `pkg.json` and
  `mozhi.lock`, matching git-sourced installs (previously local installs
  recorded an empty commit).
- **PKG002 message accuracy**: the manifest-not-found diagnostic now names
  both accepted field spellings (`entry`, with `main` accepted as an
  alias) and lists the searched manifest files (`mozhi.toml`,
  `package.toml`); the help text matches the real schema instead of
  mentioning only `main`.
- Cache entries record their URL in a `.cache-url` marker for
  debuggability.

### Tests

- `tests/pkg_native_test.sh`: 80 hermetic regression checks covering every
  degraded cache state (partial/bare/snapshot/file/empty) for install,
  global install and update; failed-update rollback; commit pinning;
  manifest validation; scopes; uninstall fallback; pkg authoring; cache
  commands. `MOZHI_PKG_LIVE=1` adds the live `github:crossberry-in/Random`
  scenarios (85 checks total, all passing). Wired into `make test`.

## [3.14.0] — 2026-12-09 — Package manager & MZX library system (M1+M2)

### Install scopes, `mz i` alias, pkg.json registries

- `mz install <source>...` gains the short alias **`mz i`** and an install
  scope model: the **default** installs project-locally into
  `<cwd>/.pkg/<name>/`; **`-g` / `--global`** installs into
  `$MOZHI_PACKAGES` or `~/.mozhi/packages/<name>/`; `--root DIR` targets a
  custom directory.
- Every install **auto-writes a `pkg.json` registry** next to the packages
  it manages (`<cwd>/pkg.json` locally, `~/.mozhi/pkg.json` globally),
  registering each package's name, version, source, repo, ref, commit and
  install time. Uninstall/update keep it in sync; the global scope still
  mirrors entries into the legacy `~/.mozhi/installed.toml`.
- `mz pkg info` (no name) prints the registry summary
  (`NAME VERSION SCOPE SOURCE`); `mz pkg info <name>` / `mz info <name>`
  show the full record (version, source, commit, scope, exports);
  `mz list` shows local and global sections; `mz pkg info` is also a
  `mz pkg` subcommand.
- Import resolution gains `./.pkg/<name>` as the first-priority root
  (also probed on every ancestor of the importing script's directory), so
  local installs resolve ahead of global ones and the standard library.

### Package infrastructure (M1, from 3.14.0-alpha.1)

- `mz install` from `github:<user>/<repo>` shorthand, `@vX.Y.Z` tags,
  `#branch`, `#<commit>`, `https://` Git URLs, `git+https://`, local
  directories and `.tar.gz` archives; uninstall/update/list [--available]/
  search/info; `mz pkg create/build/verify/inspect/list/clean`;
  `mz cache info/clean`.
- `mozhi.toml` manifest parser (`[package]` name/version/description/main/
  type + `[dependencies]`, legacy `package.toml` accepted, structural
  validation), Git clone cache `~/.mozhi/cache/git`, atomic installs
  (staging + rename + rollback), `mozhi.lock` with resolved pins.
- Safety: execvp-only Git (never a shell), https-only remote transports,
  symlink rejection, 8 MiB file cap, credentials never echoed, and no
  package script is ever executed.
- PKG001–PKG016 registered in the diagnostics registry (`mz explain` works).
- Dependency engine: recursive install in the parent's scope, 16-level cap,
  cycle detection (PKG006), identity-normalized conflict detection (PKG015).

### Source imports (M2, from 3.14.0-alpha.1)

- `import pkg`, `import pkg as alias`, `from pkg import fn1, fn2`;
  installed packages resolve ahead of the standard library, so a package
  named `math` shadows the builtin until it is removed.
- `pub fn` (and `public fn`) export visibility: package modules that declare
  `pub` expose only public functions; private access is PKG011, missing
  exports are PKG010.
- Manifest `main` key + `src/main.mz` probe added to the import resolver.

### Tests & release

- `tests/pkg_manager_test.py` (32 checks, local Git repos only, no network)
  now covers the scope model, `mz i` alias, pkg.json auto-setup/updates,
  cross-scope coexistence and uninstall sync; `tests/pkg_resolve_test.py`
  (23 checks) covers the new resolution order.
- Reference package published: `github:crossberry-in/mz-math` (add/multiply).
- Known boundary: library MZX artifact encoding (`--format mzx`) ships in a
  later 3.14.x patch (structured BLD001 error today). Docs:
  `docs/PACKAGE_MANAGER_314.md`.

## [3.13.2] — 2026-12-08 — Release version unification

- The interpreter version banner was pinned to the released version
  (3.13.2) and the published release notes are interpolated from the
  dispatched version input, so banner and release metadata can no longer
  drift apart.
- No language or CLI behavior changes.

## [3.13.1] — 2026-12-08 — Self-implemented native backend

### Mozhi-written native backend (`native/`)

- New backend for the MIR interchange **implemented in Mozhi itself**
  (`native/*.mz`, ~4.8k lines): MIR verifier, integer-profile optimizer
  (constant folding, strength reduction, dead code elimination, CFG
  simplification), structured peephole optimizer (7 rule families, deterministic
  and idempotent, full effect model for flags/memory/control flow), backward
  liveness + linear-scan register allocator with spilling, and instruction
  selection/assembly emission for **AArch64, x86-64 and RISC-V (RV64)**.
- The Rust toolchain exports a versioned MIR interchange
  (`mozhi-mir-interchange` v1, `mz export`) — the single verified channel into
  the Mozhi backend; malformed, wrong-version or semantically invalid input is
  refused with structured diagnostics and never miscompiled.
- CLI: `mz build app.mz --backend=mozhi|rust|both --target=arm64|x86_64|riscv64
  --mode=native`. `both` is a differential build that runs both executables and
  compares exit status/stdout/stderr (qemu-user aware for cross targets).
  `--backend=value` and `--backend value` both accepted; `rust` remains the
  default and the fallback; all existing commands unchanged.
- Levels O0 (no optional opts) / O1 (local) / O2 (+CFG, liveness-based dead
  assignment removal) / O3 (iterated fixpoint); every pass re-verified, failing
  passes roll back (`NAT004`).
- Tests: `tests/native_mz_backend_test.py` — differential matrix (5 programs ×
  3 targets × 4 levels, arm64/riscv64 under qemu), negative interchange tests,
  `verify`/`selftest` commands, and byte-identical determinism per
  (target, level). Wired into `make -C interpreter test`.
- Benchmarks: `bench/native_backend_compare.py` (repeated-run medians; Rust JIT
  image vs Mozhi backend O0–O3: run time, compile time, size, RSS).
- Docs: `docs/BACKEND_MOZHI_NATIVE.md` (architecture, CLI, testing, honest
  limitations — integer profile only, full bootstrap still on the roadmap).

### Fixes

- Interpreter `return` no longer swallows the statement after `if c { return }`
  (block-boundary token handling).
- Backend liveness tracks physical-register facts for the peephole pass
  (vreg-only block dataflow misjudged the `loadstr→puts` and variadic
  `xor_al→printf` ABI setups dead at O2/O3 and miscompiled bool/number prints).

---

## [3.13.0] — 2026-12-06 — Public distribution release

### Distribution

- The installable `mozhi` interpreter is now published to the **public**
  [crossberry-in/mozhi-doc](https://github.com/crossberry-in/mozhi-doc) releases by CI
  (`.github/workflows/release.yml`): 7 interpreter targets (Linux/Alpine/macOS/Windows
  via Zig cross-compilation, with the embedded native compiler linked for the
  Linux/Alpine targets) and 5 Go TUI targets, plus `checksums-sha256.txt`.
  The publishing job uses a PAT stored as the environment secret `MOZHI_DOCS_TOKEN`
  (environment `release` on the private repository); the default `GITHUB_TOKEN` cannot
  write to another repository.
- One-line, auto-detecting installer added at the root of `crossberry-in/mozhi-doc`:
  detects OS/libc/CPU, resolves the latest release via HTTP redirects (no GitHub API
  quota), verifies SHA-256, installs `mozhi` into `~/.local/bin` (or `--system` /
  `MOZHI_INSTALL_DIR`), and smoke-tests `mozhi --version`.

### Changed

- Interpreter version unified at **3.13.0**: `MOZHI_VERSION` in
  `interpreter/include/mz_version.h` is the single source of truth for the CLI banner;
  npm `@crossberryweb/mozhi` package version aligned to 3.13.0.
- The experimental native `mz` compiler intentionally remains **3.12.0 (experimental
  native)**: its banner is pinned by `universal-312.yml` and `website-binaries.yml`,
  and the Go `mz-installer` registry pins the 3.12.0 website tarballs
  (`installer/website_registry.go:20`). No language changes in this release.

### Documentation

- Adopted `docs/GRAPHICS_SPEC.md` — the complete capability audit, syntax
  compatibility report, runtime architecture and phased roadmap for the Graphics
  Engine future (Parts A–K, source-cited against `main` @ `cef00c8`).
- Added `docs/FUTURES_313.md` (3.13 cycle futures: distribution model + graphics
  engine milestones targeting 3.14.0 onward); `docs/FUTURES_312.md` now points to
  the active cycle.

## [3.11.0] — 2026-12-05 — Universal language import: python frontend v0.1

### Universal import grammar (IMPORT003/004, MZFR001)

- `import python "module.py" as alias` — foreign-language imports are now
  part of the interpreter grammar. The language name is a reserved token
  list (python, javascript, typescript, c, cpp, rust, go, java, kotlin,
  swift, zig, lua, ruby, php, csharp); unknown names are a parse error
  (`IMPORT003`) and `as <alias>` is mandatory. Import paths must be
  relative to the script, with no `..`, no backslashes and no absolute
  segments (`IMPORT004`). Frontends other than python are grammar-reserved
  only and report `MZFR001` at run time — nothing is advertised as working
  before it works (tests enforce this).
- Imported source is converted **in-process** and never executed as the
  original language: no Python interpreter, no subprocess, no network.

### Python frontend v0.1 (PYFR001–005)

- Real parser (indentation-aware tokenizer + recursive descent) emitting
  Mozhi source text: defs with default parameters, if/elif/else, while,
  for-in over iterables and `range()` (literal steps), lists/dicts,
  indexing, augmented assignment, `**`, and a documented builtin mapping
  (`print`→`echo`, `len(x)`→`(x).len()`, `sum`→`math.sum`, ...).
- Fail-fast positioned diagnostics for everything outside the subset
  (classes, try/except, lambda, f-strings, slices, tuples, keyword args,
  chained comparisons, and more — see docs/UNIVERSAL_IMPORT.md), plus a
  documented divergence table (int `/`, floored `%`, `//` via
  `math.floor(float()/float())`).
- Resource limits: 512 KiB source, 200k tokens, nesting depth 100.

### New command

- `mozhi import <file> --to mz [-o out]` converts a foreign source file to
  reviewable Mozhi source (implemented for python `.py`).

### Milestone verified end-to-end

`import python "modules/math.py" as math` → `math.add(20, 22)` prints
**42**; the program runs under `env -i PATH=/nonexistent` (no Python on
the receiving computer). Packaging uses the existing MZX 2.0 toolchain in
the experimental native compiler CLI (`mz build --format mzx --mode
portable` — pre-existing, unchanged); the wiring test runs when that
binary exists and prints an explicit skip note otherwise.
Examples: `examples/py-import/`. Spec: docs/UNIVERSAL_IMPORT.md.
Tests: tests/py_import.test.mz, tests/py_frontend_test.sh (44 checks),
tests/import_mzx_test.sh.

## [3.10.0] — 2026-11-27 — One Mozhi CLI

### Changed
- Link the internal native compiler into both Linux x64 and ARM64 npm
  executables. Build through `mozhi build` or `mz build`; no separate
  `mozhi-fast` command or Rust installation is required by package users.
- Keep a single TOML `build.mode` setting, configurable output and release
  settings, and the interpreter as the full-language compatibility default.
- Ignore the legacy `MOZHI_FAST_BIN` variable in the public CLI.
- Improve VM variable access in loop-bearing frames and reduce C scalar
  initialization overhead; add verified benchmarks and regression coverage.

### Validation and limits
- Installed-package smoke tests exercise both aliases and native output.
- A host C compiler remains necessary for native builds. The native emitter
  remains a numeric subset using binary64, not full interpreter parity.
- The npm executables are static Linux x64/ARM64 builds without OpenSSL.
  Source-only macOS/Windows raw release paths are unchanged.
- Performance reports include timeouts and partial results, not guaranteed
  Rust-level speed or a fixed execution time.

## [3.9.0] — 2026-11-27 — Registry interoperability and numeric native builds

### Added
- NxMirror fallback for `mz install` and explicit `nx:<name>[@version]`
  installs, archive/module checksum verification, restricted gzip-tar
  extraction, and recursive resolver dependencies.
- Manifest-based imports from `nx_modules/`, nearest-ancestor and sibling
  dependency discovery, and custom install destinations through `MZ_LIB`.
- `[build] mode = "interpreter" | "native"`, project-relative `output`, and
  boolean `release`; native builds use a Rust front end and host C compiler
  to emit real machine-code executables. `mz run` can select project mode.
- Optional package `binary` artifacts, explicit author-side
  `mz pkg build/publish --native`, and execute-bit restoration on install.
  Source remains necessary for imports; executables are not modules.
- Offline resolver, native compiler/build lifecycle, installer and package
  tests, documentation, and a numeric native CLI example.

### Fixed
- Manifest field scanning and default entry probes; package entry/manifest
  symlinks cannot escape package roots.
- Rust AST/code-generator mismatches and an overflowing bytecode loop bound
  that prevented compiling `mozhi-fast`.
- npm assembly now includes nested app templates/assets, requires matching
  package/release versions, and fails closed on missing/mismatched remote
  checksums. A local-build asset mode supports packaging the current source.
- Interpreter/npm versions align at 3.9.0.

### Scope and release status
- Native builds currently support a numeric scalar subset using C `double`;
  imports, dynamic collections, closures and full interpreter integer
  semantics are not supported. No fixed 0.002 ms runtime is promised.
- The Rust compiler and host C compiler are separate build-time requirements;
  the npm package does not bundle them. Linux interpreter artifacts do not
  include OpenSSL in this package build.
- Published to npm as `@crossberryweb/mozhi@3.9.0` with the `latest` tag.
  Never commit npm tokens.

---

## [3.8.0] — 2026-11-06 — App platform: .mz → .pkg → launcher → full window

#### `mz app` — the app lifecycle (launcher-side, npm distribution)
- **`mz app new <name>`** scaffolds an app project: `mozhi.toml` with an
  `[app]` identity section (reverse-DNS `id`, launcher `icon`,
  `window = full`, `kind = web|terminal`), `main.mz` entry, `src/logic.mz`
  pure-logic module (relative package import), `views/index.html`
  full-window UI, `public/` assets incl. a generated launcher icon, and a
  passing `tests/app.test.mz`.
- **`mz app build`** verifies the project with the interpreter's own
  `mozhi build` (parses the entry, resolves every import) and assembles
  `dist/<name>-<version>.pkg` — a zip with manifest, entry, `src/`,
  `views/`, `public/` (incl. the icon) and a per-file SHA-256
  `MANIFEST.txt`.
- **`mz app install`** installs from a `.pkg` or an app directory into
  `~/.mozhi/apps/<id>/` (or `./.mozhi/apps/` with `--local`), writing a
  `.mozhi-app.json` origin record. Installs verify every file against the
  `MANIFEST.txt` checksums and reject corrupt archives; re-installing the
  same id upgrades in place.
- **`mz app list`** prints the installed-apps table; **`mz app uninstall`**
  removes an entry.
- **`mz app open`** starts the app with the interpreter, waits until it
  really listens on its `[server] port` (up to 15 s), then opens it as a
  full app window in the default browser; `--no-open` serves headless
  (the mode the tests use over HTTP). `kind = "terminal"` apps run in the
  terminal instead.
- **`mz app home`** renders the launcher home screen — one colored tile
  per app (monogram, name, version) plus a numbered registry; typing a
  number opens that app. `--no-prompt` for non-TTY use.

#### Apps are Mozhi projects
- An app is a standard `mozhi.toml` project extended with `[app]`; all
  existing commands (`mozhi dev/serve/test/build/fmt/lint`) work unchanged
  in an app directory. Manifest values may be quoted or bare (the app
  parser tolerates both; `server.port` stays a bare int for `mozhi dev`).
- Working example: `examples/counter-app/` — a tap counter with its own
  launcher logo, unit-tested logic, and the full-window dark UI.

#### Fixes
- `.github/workflows/interpreter-tests.yml`: push trigger had a corrupted
  branch filter (`branches: ain]`) — push events on `main` never started
  CI. Now `branches: [main]`.
- Launcher: `out()`/`err()` tolerate closed pipes (`mz app list | head`
  no longer crashes with EPIPE).

#### Tests
- `tests/app_test.sh` — 22 offline checks covering scaffold → check →
  unit test → build → install (pkg + directory + corrupt rejection) →
  list → open (window HTML, tap endpoint mutating state, icon served as
  PNG) → home screen → uninstall. Wired into `make -C interpreter test`.

#### Honest scope
- The full window is today a browser window rendering the app's own web
  UI; state and identity live in the `.mz` app. The `.pkg` is Mozhi's app
  package — not an Android APK, and it does not install on Android. The
  same format is planned for the NoxOS v0.4 native launcher.

---

## [3.7.0] — 2026-10-26 — Runtime stability, networking & performance

> Note on versioning: this release was developed in parallel with 3.5.0 and
> 3.6.0; per the project's semver policy it ships as 3.7.0 (the work was
> originally tracked as "3.5.1" before those releases landed).

### Runtime stability and language features

#### Function arity validation (RUNTIME010)
- Calling a function with the wrong number of arguments is now a controlled
  `RUNTIME010` error naming the function, the expected and actual argument
  counts, and the call site. Previously the interpreter read past the end of
  the argument array (ASan: heap-buffer-overflow, 8 bytes) and could crash.
  The validation applies uniformly to plain calls, nested/recursive calls,
  anonymous functions, constructors, and module-member functions.

#### Default parameter values
- `fn greet(name, greeting = "Hello")` — defaults are evaluated once per
  invocation, in parameter order, inside the call environment, so a default
  may reference earlier parameters (`fn f(a, b = a * 2)`). Array, map and
  call-expression defaults are supported. A required parameter after a
  defaulted one is a parse error. An omitted argument is distinct from an
  explicit `null`.

#### Variadic / rest parameters
- `fn log(level, ...items)` collects surplus arguments into a standard
  array. The rest parameter must be the last parameter and only one is
  allowed; it composes with default values.

#### Safe navigation `?.` and null coalescing `??`
- `req_opts?.task` returns `null` when the receiver is `null`; missing map
  keys yield `null` (documented). `left ?? right` is lazy and returns
  `right` only for `null` — `false`, `0` and `""` are NOT null. `??` binds
  at the same precedence as `or`; `?.` at call precedence. Plain `.` on
  `null` still errors — safe access is opt-in. A lone `?` produces a
  targeted illegal-character hint.

#### String method aliases
- `to_lower()`/`to_lowercase()` → `lower()`, `to_upper()`/`to_uppercase()`
  → `upper()`, `length()` → `len()`. Aliases dispatch to the canonical
  implementations, so behavior and error messages are identical.

### Networking

#### Recoverable HTTP client
- `http.get/post/request` no longer abort the program on transport failures.
  Every request returns `{ ok, status, error, body, headers }`; DNS failure,
  refused connection, timeout, TLS failure and unreachable hosts return
  `{ ok: false, status: 0, error: "<reason>", body: "" }` and the program
  continues. Non-2xx statuses are responses, not transport errors.
- `method` is optional in `http.request` (defaults to `"GET"`); new
  `timeout` (default 15 s) and `connect_timeout` (default 10 s) options;
  64 MB response cap; non-blocking connect with `poll`.

#### Native HTTPS/TLS
- `https://` URLs are served by native OpenSSL TLS when built with
  `MZ_HAVE_OPENSSL` (default when libssl is present): SNI, certificate
  chain + hostname verification always on, OS trusted store. Release
  binaries built with zig have no TLS — `https://` returns a recoverable
  error there (documented). No `curl` subprocess fallback is used.

#### Registry freshness
- Registry fetches (`mz search`, `mz install`, interpreter fallback) send
  `Cache-Control: no-cache` and a unique `nocache` query parameter.
  Metadata freshness only — integrity checks unchanged.

### Performance

Measured with the new `bench/` suite (median of 7, warm cache, output
verified before timing; x86_64 Linux, gcc -O2; Python 3.12.15 reference):

| workload   | before | after  | speedup | vs python3 |
|------------|-------:|-------:|--------:|-----------:|
| float_arith (1M) | 252.2 ms | 122.4 ms | 2.1x | 0.79x |
| int_arith (1M)   | 218.7 ms | 109.4 ms | 2.0x | 0.69x |
| loop1m           | 215.2 ms | 106.2 ms | 2.0x | 0.84x |
| funcalls (200k)  |  89.8 ms |  45.2 ms | 2.0x | 1.02x |
| recursion fib(20)|   9.9 ms |   6.1 ms | 1.6x | 0.48x |
| arrays (100k)    |  43.2 ms |  23.2 ms | 1.9x | 0.67x |
| strings (20k)    |  24.6 ms |  14.2 ms | 1.7x | 0.85x |

(After-numbers are the final 3.7.0 tree, which also carries 3.6.0's
reference-counted environments and by-reference returns; earlier
mid-cycle measurements without those were a few percent faster.)

Versus the 3.4.0-era measured baseline for the float loop (1056.02 ms
reported at task start), the same benchmark now runs in ~122 ms — about
8.6x faster. Startup (~2.8 ms, process included) is ~4.5x faster than
python3. Mozhi is faster than Python 3.12 on 7 of the 10 workloads and
level on function calls.

Implementation (no behavior change):
- Object shell pool: per-thread free list for `Object` allocations
  (profiling showed ~22M malloc/free per 1M loop iterations).
- Immortal singletons for `null`/`true`/`false`.
- Immutable scalars (int/float) are reference-shared instead of copied on
  variable reads and clones; a template-engine `neg` filter that mutated
  its (possibly shared) input in place was fixed to allocate.
- Environment: variable names are interned; `Environment`/`EnvEntry`
  shells are pooled per-thread (composes with the 3.6.0 reference-counted
  environments: pooling applies at refs==0 release).
- Assignment statements return the `null` singleton instead of cloning
  the assigned value (the result is always discarded).

### Numeric correctness (int64)

- Integers are 64-bit signed: `1 + 2 + ... + 1000000` prints
  `500000500000` (previously wrapped to `2147483647` through a
  double-detour + `(int)` cast). Integer arithmetic is exact within
  int64; `+`/`-`/`*` overflow promotes to float (documented);
  `INT64_MIN / -1` promotes instead of trapping; out-of-range literals
  are a parse error (`-9223372036854775807 - 1` for the minimum).
- Integral floats print with an explicit `.0` (Python-style,
  `500000500000.0`) instead of `5e+11`; non-integral floats keep `%g`.
- `abs`/`math.abs` handle the full int64 range.

### Tests
- New `tests/lang_features_test.sh` (30 checks) and
  `tests/http_client_test.sh` (13 checks), wired into `make test`.
- Numeric regression programs cover int64 limits, overflow promotion and
  mixed arithmetic. Pooled/shared-object hot loops pass clean under
  ASan/UBSan.

---
## [3.6.0] — 2026-10-26 — Ecosystem runtime prerequisites

### Added
- `args` builtin: the argv words that follow the script path, as an array
  of strings. Works for both `mozhi run script.mz a b` and
  `mozhi script.mz a b`. CLI-facing packages (mz-click, mz-typer) are
  built on it; unset (empty array) for `mozhi test`, the REPL and the
  dev server.
- `hash` native module: `sha256`/`sha1` (+`*_bytes` variants returning
  byte arrays), `hmac_sha256`/`hmac_sha1` (+`*_bytes`), `hkdf_sha256`
  and `random_bytes` (OS CSPRNG via /dev/urandom, fails loudly rather
  than degrading). Verified against official vectors: RFC 6234 SHA
  vectors, RFC 4231 HMAC-SHA256 cases 1-2, RFC 2202 HMAC-SHA1 case 2,
  RFC 5869 HKDF-SHA256 test case 1.

### Notes
- No cryptographic primitive is implemented in-tree: digests, HMAC and
  HKDF come from the vendored IETF reference implementation of RFC 6234
  (`interpreter/vendor/sha-rfc6234`, committed for hermetic builds, see
  its NOTICE.md). This satisfies the project rule of never rolling our
  own crypto and unlocks mz-jwt (HS256), mz-cryptography and the
  websocket handshake (SHA-1) in the package ecosystem.
- New test suites: tests/hash.test.mz (in-language vectors) and
  tests/hash_test.sh (rejection paths + args behavior), both wired into
  `make test`. ASan/UBSan clean on the new code paths.

## [3.5.0] — 2026-10-26 — Byte primitives for the package ecosystem

### Added
- `char(n)` builtin: single-character string from a byte code (0..127).
  Byte-oriented by design — packages use it for ANSI escape sequences,
  base64 alphabets and hex tables. Codes above 127 are rejected with a
  diagnostic so callers cannot accidentally produce invalid UTF-8.
- `ord(s[, i])` builtin: byte value (0..255) of the character at index
  `i` (default 0). Pairs with `char()` for encode/decode work.
- New test suite `tests/char_ord.test.mz` (round-trips, ASCII boundaries).

### Notes
- Prerequisite for the native package ecosystem (mz-rich terminal
  styling, mz-cryptography base64/hex codecs). Language semantics are
  otherwise unchanged.

## [3.4.0] — 2026-10-26 — AI Diagnosis: new default diagnosis service

### Changed
- AI Diagnosis now uses `https://blockrun.ai/api/v1/chat/completions`
  (model `nvidia/gpt-oss-20b`) as its default anonymous, keyless
  service. Verified live on 2026-10-26: OpenAI-compatible request/response
  shape, system+user messages, non-streaming JSON, ~1-3 s latency for
  diagnostic-sized prompts, and graceful HTTP 400 handling for unknown
  models. The previous default (text.pollinations.ai) had a ~1 request
  per 30 s per-IP anonymous window; the new default showed no rate limit
  under repeated back-to-back requests.
- The pollinations-specific `seed` field is no longer sent, and the
  rate-limit notice no longer claims a 30-second window (services differ).
- The request now carries the model id from the new `MOZHI_AI_MODEL`
  environment variable (default `nvidia/gpt-oss-20b`), so self-hosted or
  alternative endpoints can pin any model without rebuilding
  (mirrors `MOZHI_AI_ENDPOINT`).

### Fixed
- Version strings: the AI Diagnosis User-Agent and AI context payload
  still reported `3.2.0` after the 3.3.0 release. All user-visible
  version strings now derive from a single `MOZHI_VERSION` macro
  (`include/mz_version.h`), so release bumps cannot leave stale copies
  behind.
- `tests/pkg_test.sh`: the launcher-passthrough check hard-coded the
  `Mozhi 3.3.0` version string; it now accepts any semver output.

## [3.3.0] — 2026-10-26 — Package manager (`mz install`) & package-aware imports

- npm launcher: built-in package manager — `mz install <name|@user/repo|file.mz.pkg.zip|dir>`
  (with `<name>@<tag>` pinning), `mz uninstall`, `mz list`, `mz search`, and the
  author-side `mz pkg new|check|zip` scaffolding.
- Package structure verification on every install: `package.toml` manifest with a
  resolvable entry module, traversal-safe zip extraction (zip-slip, zip-bomb, CRC checks).
- Registry: version-controlled `mozhi-registry.json` (public mozhi-doc repo), fetched
  live with offline fallbacks (cached copy, bundled snapshot). Env overrides:
  `MOZHI_REGISTRY_URL`, `MOZHI_GH_API`, `MOZHI_LIBS_URL`.
- New seed packages published from tagged releases: `strings`
  (crossberry-in/mozhi-strings) and `datetime` (crossberry-in/mozhi-datetime) —
  `mz install strings` downloads `strings.mz.pkg.zip` from the release.
- Interpreter: installed packages resolve from `~/.mozhi/pkg/`, `./.mozhi/pkg/` and
  `$MZ_LIB/pkg/` and bind with module (namespace) semantics, so bare
  `import strings` + `strings.reverse(...)` works like native modules.
- Diagnostics: unresolved imports now report `package 'x' is not installed` with
  `mz install` help text (IMPORT001); stale `mozhi add` references removed.
- Imports relative to the script's directory now resolve against the script dir
  (not the CWD): `import mod from "../src/mod.mz"` works from any directory.
- `mz pkg new` templates ship a release.yml GitHub Actions workflow: pushing a
  `v*` tag builds the package zip via `git archive` (with `.github export-ignore`)
  and attaches `<name>.mz.pkg.zip` to the auto-created release.
- Tests: tests/pkg_test.sh — 40 offline end-to-end checks (mock registry + GitHub
  API, sandboxed HOME), wired into `make test`.

## [3.2.1] — 2026-10-26 — npm packaging: Node.js support policy refresh

### Changed
- npm package: `engines.node` raised from the EOL-era `>=14` to `>=22`.
  Node.js 14, 16, 18 and 20 have reached end of life; the release lines
  still receiving security updates as of 2026-10-26 are 22.x (Maintenance
  LTS, EOL 2027-04-30), 24.x (LTS, EOL 2028-04-30) and 26.x (Current,
  upcoming LTS). The launcher still runs on end-of-life Node — it only
  uses `child_process`, `fs` and `path` — but now prints a one-time,
  non-blocking end-of-life notice naming the supported lines.

### Fixed
- npm launcher: the published 3.2.0 tarball carried a mangled error-message
  prefix (`ozhi]` instead of `[mozhi]`); 3.2.1 ships the corrected launcher
  that already existed in the repository, so the published package and the
  repo are back in sync.

---

## [3.2.0] — 2026-10-25 — Error Diagnostics, AI Diagnosis & "mz"

### Added
- **Central diagnostics engine** (`mz_diag.h`, `mz_diag.c`, `mz_diag_render.c`):
  one shared model for lexer, parser, name resolution, runtime, imports,
  standard library and CLI. Every diagnostic carries a stable code, severity
  (error/warning/info/hint), category, title + reason, file span with
  end position, a suggested fix, related-diagnostic links and the official
  docs URL generated from the code registry.
- **Terminal error UI**: caret spans under the exact token, source line
  context, matched-delimiter positions ("Expected ')' to match '(' opened
  at line 1, column 13"), ANSI colors with NO_COLOR/--no-color/--color
  control, terminal-width-aware truncation, unicode width handling
  (wide code points = 2 cells, tab = 1), compact/verbose modes
  (`--verbose` shows grouped cascades), and strict output separation
  (program output → stdout, diagnostics → stderr).
- **Machine-readable output**: `mozhi --json` emits schema
  `mozhi.diagnostics.v1` (code, severity, category, message, reason, help,
  file, line, column, endLine, endColumn, documentation, related,
  suppressed + summary). Coordinates are 1-based; a column counts Unicode
  code points, tabs count as one.
- **Free AI Diagnosis** (opt-in for scripts, automatic in interactive
  terminals): anonymous, keyless HTTPS service explains the error after the
  local diagnosis. Minimal context only (≤4 error entries + ≤1.2 KB source
  snippet), credential scrubbing ([REDACTED]), 20 s bounded timeout,
  256 KB response cap, response validation, advisory-only rendering with a
  "may be wrong" disclaimer. All failure modes (offline, DNS/TLS, timeout,
  rate limit, bad response, oversized) degrade to one
  "AI Diagnosis unavailable" line + error-index link with the exit code
  untouched. Controls: `--no-ai`, `--ai`, `MOZHI_NO_AI`, `MOZHI_AI`,
  `MOZHI_AI_TIMEOUT_MS`, `MOZHI_AI_ENDPOINT`, `MOZHI_AI_MAX_CONTEXT`.
- **`mz` short command**: the npm package installs `mozhi` and `mz` from
  the same launcher (identical behavior guaranteed by construction) and
  install.sh symlinks `mz → mozhi` with foreign-executable conflict
  detection (an existing unrelated `mz` is left untouched with a warning).
- **New error codes**: LEX001–004, PARSE001–005, NAME001–002,
  RUNTIME001–004/006/007/009, IMPORT001–003, STDLIB001, CLI001–004 —
  documented per code at https://crossberry-in.github.io/mozhi-doc/errors/
  (pages generated from the interpreter's registry; consistency enforced
  by `mozhi-doc/scripts/gen_error_docs.py --check`).

### Fixed
- **Runaway recursion crashed the process** (SIGSEGV at ~100k frames, or
  silent exit 0 with empty output): added a call-depth guard (8000) that
  reports RUNTIME006 "Stack overflow" and raises the stack rlimit at
  startup. Verified: depth 5000 completes, runaway recursion exits 1 with
  a diagnostic instead of crashing.
- **`5.bxor(3)` reported as a confusing number-literal error**: the lexer
  consumed the trailing dot (`5.` became a float), hiding the method call.
  A dot is now only part of a number when followed by a digit, so
  `5.bxor(3)` correctly reports RUNTIME004 "Unknown method 'bxor' on int"
  with a no-bitwise-operators hint. `3.14` still lexes as a float.
- **Unterminated strings and block comments were silent**; now LEX002 /
  LEX004 with the opening position. Unknown escape sequences (`"\q"`) now
  warn as LEX003 (token behavior unchanged for compatibility).
- **`import("math")`** now explains the bare-keyword syntax (IMPORT002)
  instead of a generic "Expected module name".
- **Undefined variables** suggest the closest known name
  (`did you mean 'count'?`, edit distance ≤ 2 over visible scopes +
  builtins) as NAME001 with a span over the identifier.
- **`mozhi frobnicate`** (unknown word, not a path) reports CLI002
  "unknown command" instead of a misleading "Cannot open file";
  `mozhi run` without a file reports CLI003 with the usage line.
- **"Parse errors" wrapper no longer printed** on top of the real parse
  diagnostics when the engine is attached.

### Changed
- Version bumped to 3.2.0; `mozhi help` documents the new global flags.
- `make test` now also runs `tests/diagnostics_test.sh` (32 checks),
  `tests/ai_test.sh` (19 mock-endpoint checks), `tests/mz_alias_test.sh`
  (12 equivalence checks) and the docs-consistency check.
- Makefile auto-detects OpenSSL (`MZ_HAVE_OPENSSL`); `MOZHI_NO_TLS=1`
  forces a no-TLS build. TLS enables the AI Diagnosis HTTPS transport;
  no-TLS builds report graceful unavailability.



## [3.1.1] — 2026-10-25 — Identifier Shadowing Fix

### Fixed
- **Language semantics**: user variables and function parameters now shadow
  same-named builtins. Identifier resolution consulted the builtin table
  before the environment, so a parameter named `input` (also `len`, `str`,
  `keys`, `push`, ...) silently resolved to the builtin *function object*
  instead of the passed value — string methods on such parameters failed
  with `Unknown method` and returning them corrupted concatenation.
  The environment is now consulted first; builtins remain a fallback for
  names the program does not define.
- Added `tests/shadow.test.mz` regression suite (wired into `make test`
  and CI) covering parameter shadowing, local shadowing, method calls on
  shadowed parameters with the `or` operator, and builtin fallback.

### Notes
- First interpreter release line served through the public installer
  (`install.sh`); the v3 language/runtime (web, fs, db, template modules)
  ships to end users for the first time with this version.
- Operator forms: `and` / `or` are the canonical logical operators;
  `&&` / `||` are not part of the language.

## [3.1.0] — 2026-10-24 — Security Hardening Pass

### Fixed — Security
- **fs sandbox**: path resolution for not-yet-existing targets now validates
  the nearest *existing* ancestor with `realpath()`. The previous check only
  validated the immediate parent, so a symlinked directory earlier in the
  path could escape the sandbox when intermediate directories did not
  exist. Time-of-check/time-of-use races from concurrent filesystem changes
  remain out of scope (documented in docs/WEB_GUIDE.md).
- **fs.list**: initialize entry metadata before `lstat()` and set metadata
  only when the call succeeds (fixes undefined behavior on stat failure).
- **HTTP server**: request headers are now bounded and time-limited —
  64 KiB aggregate header cap, a single monotonic-clock deadline enforced
  across the request line and all header lines, and oversized header lines
  are rejected instead of being silently truncated and accepted.

### Added — Tests & CI
- `tests/hardening_test.sh`: regression suite for the fixes above
  (symlink-ancestor escape, header deadline, oversized header line,
  64 KiB aggregate cap, post-attack liveness).
- `make -C interpreter test` repaired: the target referenced a
  non-existent `tests/run_tests.mz`; it now runs the real unit suites
  (math, json, map, fs_sandbox), the HTTP integration suite and the
  hardening suite.
- `make debug` now builds with ASan + UBSan and undefined behavior is
  fatal (`-fno-sanitize-recover=undefined`).
- New GitHub Actions workflow (`.github/workflows/interpreter-tests.yml`)
  runs the release test matrix plus sanitizer unit suites on every push
  and pull request.
- **HTTP server**: worker threads now close the connection socket when
  the request finishes. Previously every served request leaked one file
  descriptor and kept the socket open until the peer timed out, so native
  `http` module calls against a local Mozhi server stalled for the full
  read timeout (15 s by default).
- `web.version()` now reports 3.1.0 (was still 3.0.0).

- Known limitation (pre-existing, unchanged by this release): the
  interpreter retains part of its heap until process exit; sanitizer runs
  should set `ASAN_OPTIONS=detect_leaks=0` and rely on UBSan for
  undefined-behavior detection.

## [3.0.0] — 2026-10-24 — Native Full-Stack Web Platform

Mozhi becomes a full-stack development language: HTTP server, HTML
templates, JSON, filesystem sandbox, and SQLite — all implemented natively
inside the C interpreter runtime. No PHP, Python, Node.js, or external
language bridges are required for server-side functionality.

### Added — Native Modules (import binding)
- **`import math`** — constants (`pi`, `e`, `tau`) and `sqrt`, `pow`, `abs`,
  `floor`, `ceil`, `round(x[, precision])`, `sin/cos/tan/asin/acos/atan/atan2`,
  `exp`, `log`, `log10`, `min/max/sum/average` (array or varargs),
  `random`, `random_int`, `seed`, `safe_div`. Documented numeric error
  policy: domain errors and overflow raise errors, never NaN/Inf.
- **`import json`** — strict RFC 8259 `parse` (position-tagged errors,
  depth limit, \uXXXX + surrogate pairs), `stringify`,
  `stringify_pretty`, `validate`.
- **`import web`** — native HTTP server: `web.create([config])`,
  `app.get/post/put/patch/delete/options/head(path, handler)`,
  route params (`:id`, `*rest`) with exact > param > wildcard precedence,
  middleware (`app.use` + `next()` continuation), static file serving with
  MIME map and traversal protection, `res.html/text/json/status/header/
  cookie/render/redirect/send`, custom 404/500 handlers, request logging,
  configurable `read_timeout`/`body_limit`, thread-per-connection workers
  serialized behind the interpreter lock, graceful shutdown (SIGINT/SIGTERM
  drain, `app.shutdown()`), auto-OPTIONS `Allow` responses.
- **`import http`** — HTTP client: `get`, `post`, `request({method, url,
  headers, body})` returning `{status, body, headers}`; chunked response
  decoding; header-injection guards.
- **`import fs`** — sandboxed filesystem: `read/write/append/exists/list/
  mkdir/remove/stat/set_root/get_root`. `..` rejected, symlink escape
  verified via realpath, non-recursive removal by default.
- **`import db`** — SQLite via libsqlite3: `connect({driver, path})`,
  `conn.query(sql, params)` (array of maps), `conn.exec(sql, params)`
  (`{affected_rows, last_insert_id}`), `begin/commit/rollback`,
  `conn.migrate([{name, sql}])` with `_mozhi_migrations` tracking,
  `conn.close()`. All values bound through prepared statements.
- **`import template`** — standalone template access: `render`,
  `render_string`, `strict`.
- Native modules take precedence over file-based lookups and are bound by
  `import name` and `import alias from "pkg"` (pkg resolved through the
  `mozhi-` prefix too).

### Added — Maps (objects)
- New `map` value type with insertion-ordered string keys:
  literals `{ key: value }` (nestable), `m.key` and `m["key"]` reads
  (missing key → null), property/index assignment and creation,
  nested-chain assignment (`m.a.b = 1`), compound assignment (`m.n += 1`),
  `keys/values/has/delete/set/len`, for-in over keys, reference semantics
  with refcount-based memory management, JSON-compatible printing.

### Added — Template engine
- `{{ expr }}` auto-escaped, `{{{ expr }}}` raw, `{% if/elif/else %}`,
  `{% for x in expr %}` with `loop.index/first/last`, `{% include %}`,
  `{% extends %}` + `{% block %}` layouts, `{% set %}`, `{# comments #}`.
- Filters: `upper`, `lower`, `trim`, `length`, `default(v)`, `escape`,
  `json`, `safe`.
- Safe expression language (literals, paths, indexing, arithmetic,
  comparisons, logic — no function calls, no host access).
- Missing variables render empty (`template.strict(true)` to error);
  mtime-key parsed-template cache.

### Added — CLI (interpreter)
- `mozhi run`, `mozhi new [--template web|minimal]`, `mozhi dev`
  (auto-reload watchdog over entry + mozhi.toml + views),
  `mozhi serve [--host] [--port]`, `mozhi test` (per-file PASS/FAIL,
  exit-code CI friendly), `mozhi fmt` (string/comment-aware re-indent),
  `mozhi lint` (parse checks + if-assignment warning),
  `mozhi build` (import resolution + dist/ bundle), `mozhi version`.

### Added — Project configuration
- `mozhi.toml` support: `[project]` (name/version/entry), `[server]`
  (host/port/read_timeout/body_limit/log), `[paths]` (public/views/data);
  validated with useful errors; consumed by dev/serve/build.

### Added — Assertions and utilities
- Builtins: `assert`, `assert_eq`, `assert_ne`, `assert_null` (abort with
  detailed messages), `time`, `time_ms`, `clock_ms`, `env`, `fail`, `exit`.

### Added — Examples, tests, docs
- `examples/mozhi-web/` — full-stack demo (templates with layout, JSON API
  with validation, SQLite notes with migrations, sandboxed fs listing,
  security headers, custom 404s) + README.
- `tests/` — math/json/map/fs-sandbox unit tests + `integration_test.sh`
  (29 curl-based checks: routing, escaping, SQL-injection resistance,
  traversal guards, 413, security headers).
- `docs/WEB_GUIDE.md`, `docs/TESTING.md`, `docs/CLI.md`;
  `interpreter/Makefile` (make / make debug / make test / make clean).

### Fixed — pre-existing interpreter bugs
- `let` was not a keyword in the C interpreter (only `const`) — scripts
  using `let` silently mis-parsed; `let` now aliases `const`.
- Multiple `let/const` declarations aborted evaluation with
  "Undefined variable" (program loop advanced past statement tokens).
- `x == null` and boolean equality (`flag == false`) raised
  "Cannot perform arithmetic on non-numbers" — null/boolean equality and
  `and`/`or` precedence fixed.
- Map literals parsed but evaluated wrongly (keys treated as variables).
- Assignments inside `for`/`for-in` bodies were scoped to the loop frame —
  accumulators (`total = total + n`) never propagated out.
- `echo`/`print`/`string()` printed `<array>`/`<object>` placeholders —
  now render full literal form recursively.
- Use-after-free in `eval_array` error path; `let alias = container`
  double-free at env teardown (fixed via reference counting).

### Changed
- Arguments are reference-counted; arrays/maps pass by reference into
  function calls (`push` mutations visible to callers), matching the
  method-call behavior.
- `import` for native module names binds the module object (previously
  only file-based packages existed for these names).

### Platform notes
- Interpreter builds with gcc/clang/zig cc; requires `-lpthread` and
  `-lsqlite3` (or `-D MOZHI_NO_DB` / `-D MOZHI_NO_NETWORK` fallbacks for
  constrained targets; the Windows cross-build compiles without SQLite).
- HTTP server supported on POSIX (Linux/macOS); Windows networking via
  winsock for the client builtins.

---

## [2.7.0] — 2026-08-08 — Library Support & Cloud Registry

### Added — pkgs-mz Cloud Registry Integration
- **Module resolver now checks pkgs-mz cloud first** before falling back to mozhi-doc registry
- User-published packages (from `mzpkg push`) are automatically available via `import`
- Supports both official packages and user packages (`author/package-name`)

### Added — 30+ New Built-in Functions
- **JSON**: `json_encode(value)`, `json_decode(string)` — full JSON serialization/deserialization
- **HTTP**: `http_get(url)`, `http_post(url, body)` — HTTP requests via curl
- **Process**: `run(command)`, `exec(command)`, `exit(code)` — shell commands and process control
- **Time**: `now()`, `timestamp()`, `sleep(seconds)` — time operations
- **String**: `split(s, sep)`, `join(arr, sep)`, `replace(s, from, to)`, `starts_with(s, prefix)`, `ends_with(s, suffix)`
- **Array**: `sort(arr)`, `reverse(arr)`, `contains(arr, val)`, `range(n)`, `format(template, args...)`
- **Functional**: `map`, `filter`, `reduce`, `zip`, `enumerate`, `keys`, `values`

### Added — Value JSON Support
- `Value::to_json()` — serialize any Mozhi value to JSON string
- `Value::from_json(string)` — parse JSON string into Mozhi value
- Supports nested objects, arrays, strings, numbers, booleans, null

### Optimized — Library Resolution
- Faster package lookup with cloud API priority
- Auto-install from pkgs-mz.cloud when package not found locally
- Better error messages with installation hints

### Fixed
- Module resolution now correctly handles `author/package` format
- Library auto-install works with both registries
- Better handling of missing packages with helpful error messages

---

## [2.5.0] — 2026-08-03 — C Interpreter upgrades

### Added — array / matrix programming
- **Array element assignment**: `a[i] = v` and nested `m[i][j] = v` now mutate
  arrays in place (previously errored with "Invalid assignment target").
- **Compound element assignment**: `a[i] += v`, `a[i] *= v`, etc.
- Functions can now **return arrays and matrices** safely (fixed a use-after-free
  that crashed when a function returned a local array, e.g. built with `push`).
- `push`/`pop` inside functions work reliably (no more double-free crash).

### Added — literals
- **Trailing commas** in array literals: `[1, 2, 3,]`.
- **Multi-line array / matrix literals** with trailing commas:
  ```
  M = [
      [1.0, 2.0,],
      [3.0, 4.0,],
  ]
  ```

### Fixed — scoping
- Assignment inside a function is now **local to that function**: a function's
  `i = 0` no longer overwrites a same-named variable in the caller's scope.
  Blocks (`if`/`while`/`for`) still update the enclosing scope as documented.

### Added — math builtins
- `min(a, b)`, `max(a, b)`, `round(x)`, `clamp(x, lo, hi)`.

### Standard library
- `std/math`: added NN helpers `sigmoid`, `tanh`, `relu`, `lerp`, `clamp_value`,
  `log2`, `log10` (built on the native `exp`/`log`/`pow`/`clamp` builtins).

---

## [0.1.0] — 2026-08-01

### Added — Monorepo Structure

Complete Rust workspace with 28 crates:

**Compiler (12 crates):**
- `mozhi-lexer` — Tokenizer for Mozhi source code
- `mozhi-parser` — Recursive descent + Pratt expression parser
- `mozhi-ast` — Abstract Syntax Tree definitions
- `mozhi-semantic` — Scope resolution, type checking
- `mozhi-optimizer` — Dead code elimination, constant folding, inlining
- `mozhi-codegen` — IR and bytecode generation
- `mozhi-backend-llvm` — LLVM native code backend
- `mozhi-backend-wasm` — WebAssembly backend
- `mozhi-backend-c` — C transpiler backend
- `mozhi-backend-native` — Direct machine code backend
- `mozhi-diagnostics` — Error messages, source locations, hints
- `mozhi` (main) — Compiler binary entry point

**Runtime (9 crates):**
- `mozhi-memory` — Memory allocator, arena, memory pool
- `mozhi-gc` — Mark-sweep garbage collector
- `mozhi-threads` — OS thread management
- `mozhi-async` — Async runtime, task scheduler, futures
- `mozhi-io` — I/O operations (stdin, stdout, files)
- `mozhi-fs` — Filesystem operations
- `mozhi-net` — TCP, UDP, HTTP, WebSocket, DNS, TLS
- `mozhi-time` — Timestamps, durations, sleep
- `mozhi-process` — Process spawning, pipes, signals

**CLI Tools (7 crates):**
- `mozhi-cli` — Command-line interface
- `mozhi-package` — Package manager
- `mozhi-formatter` — Code formatter
- `mozhi-linter` — Static analysis linter
- `mozhi-language-server` — LSP server
- `mozhi-debugger` — Source-level debugger
- `mozhi-repl` — Interactive REPL

**Standard Library (13 modules in Mozhi .mz):**
- `std/core` — Built-in functions (echo, len, typeof, type conversions)
- `std/math` — Math functions (abs, pow, factorial, gcd, is_prime, fibonacci)
- `std/string` — String operations (upper, lower, trim, split, replace)
- `std/collections` — Array operations (sort, sum, max, min, contains)
- `std/json` — JSON parser (stub)
- `std/http` — HTTP client (stub)
- `std/crypto` — Cryptography (stub)
- `std/random` — Random numbers (stub)
- `std/os` — OS interface (stub)
- `std/regex` — Regular expressions (stub)
- `std/path` — Path manipulation (stub)
- `std/datetime` — Date and time (stub)
- `std/testing` — Testing framework (assert_eq, assert_ne, run_tests)

**Editor Extensions:**
- `editor/vscode/` — VS Code extension (TypeScript)
- `editor/neovim/` — Neovim plugin (Lua)
- `editor/zed/` — Zed extension (Rust/JSON)
