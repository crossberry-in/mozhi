# Historical native development checkpoint

Current target is exactly **3.11.0**; see [current work](NATIVE_311_WORK.md) and
[offline manual](native311/index.md). The results below are the historical
`e3ba950` checkpoint, not the latest version/test/performance evidence.

Recorded 2026-11-27. **Experimental `3.11.0-dev.1`, not release 3.11.0.**
Repository branch: `arena/5489fe5b-mozhi`; base of the current implementation work:
`893f36571011feb487c93fcedf794faf7f5cb375` (previous integer optimization).
This slice is being committed/pushed as development work at the user's request,
not published to a registry, tagged or released. The existing 3.10 shipping C/npm
execution path is preserved.

Start with [commands and supported language profile](NATIVE_311.md) and
[architecture/format](NATIVE_311_DESIGN.md). This record separates implemented
code from unexecuted CI and the much larger master-specification release gates.

## Implemented source and evidence map

| Paths | Implemented work |
|---|---|
| `Cargo.toml`, `Cargo.lock`, `.gitignore` | New local workspace crates, dependency lock, generated artifact exclusions; unused LLVM dependency scaffold fixed so offline workspace resolves |
| `compiler/frontend/` | Bounded scalar lexer/parser/type-directed lowering, evaluation order snapshots, explicit rejection of unsupported features |
| `compiler/mir/` | Typed non-SSA slot MIR, graph/type/reference/arity and must-initialization verifier |
| `compiler/mzx/` | Bounded deterministic draft MZX 1.0 serializer/reader, CRC and format/ABI checks; no source payload |
| `compiler/optimizer/` | Verified local constant propagation/truthiness/copy replacement and unreachable-block pruning; no arithmetic/error-eliding DCE |
| `compiler/backend/native/` | Actual x64 SysV and AArch64 AAPCS64 instruction emitters, spills, helpers, branch fixups and stack probing; ARM runtime evidence still absent |
| `compiler/main/` | Native CLI, source/MZX check/build/run/verify/inspect, atomic output, JSON errors, embedded standalone JIT, opt-in O1, strict single-mode project configuration |
| `runtime/engine/` | Lazy compilation, bounded execution, RW→RX ownership, isolated runs, scalar intrinsics, experimental C shared/static ABI and benchmark example |
| `runtime/engine/tests/mir_differential.rs` | Independent integer oracle for 128 directly generated MIR loop programs, O0/O1 serialization/optimization and first/warm execution comparisons |
| `scripts/native311_package.py`, `npm/native-notices/` | Native npm/deb staging with ELF/dependency/GLIBC/native-runner checks, checksums, licenses and explicitly incomplete SBOM |
| `tests/native311_test.py` | Source/MZX/standalone/shared ABI/concurrency/golden/C-differential/limits/CLI tests, including real kernel executable-memory denial |
| `tests/native311_package_test.py` | Real offline npm tarballs, prefix/global install, uninstall, lockfile `ci`, aliases, ELF content and extracted `.deb` execution |
| `tests/native311_trace.py` | Actual Linux exec/process/memory syscall tracing; rejects W+X attempts and requires anonymous RW→RX finalization for JIT paths |
| `tests/native311_fuzz_smoke.py`, `tests/fixtures/native311/` | Bounded seeded mutations and canonical source/MZX fixture; not a coverage-guided fuzz campaign |
| `benchmarks/native311.py`, `benchmarks/results/native-311-dev1/` | Reproducible small LCG baseline with output verification, separate builds/CLI startup/first/warm phases, raw samples and binary identity |
| `.github/workflows/native-311.yml` | Pinned native x64/ARM64 runner matrix plus rebuilt instrumented-std sanitizer jobs, no publication or secrets; workflow not run in this session |
| `docs/NATIVE_311*.md`, README development note | Experimental contract, unsupported features, evidence, migration and release gaps |

Other preexisting modified documentation and historical benchmark files are not
attributed to this native implementation and have not been discarded/reset.
The prior scaffold crates outside the native path do not gain features merely
because `cargo test --workspace` resolves/builds them; many still have zero tests.

## Latest executed checks

The isolated tools used locally are Rust/Cargo 1.85.0 under ignored
`interpreter/build/native-opt/tools/`. Substitute a normal installed `cargo`/`rustc`
in the commands below. Build artifacts/tool caches are not committed.

| Command/check | Actual result |
|---|---|
| `cargo build --offline --locked --release -p mozhi -p mozhi-engine` | PASS, native Linux x64 executable and shared/static libraries |
| `cargo test --offline --locked --workspace --all-targets` | **31 Rust tests PASS**, including three project-config tests and the direct-MIR differential test |
| `MOZHI_311_BIN=target/release/mz MOZHI_311_LIB=target/release/libmozhi_engine.so python3 -B tests/native311_test.py` (absolute env paths locally) | **23/23 PASS**, no skips in this release run |
| `python3 -B tests/native311_package_test.py` | **4/4 PASS**, offline local tarballs and isolated prefix/global installs, no publication or system installation |
| `python3 -B tests/native311_fuzz_smoke.py --binary target/release/mz --cases 2000 --seed 311` | PASS, 19 accepted valid inputs, no crash/timeout; mutated programs not executed |
| `python3 -B tests/native311_trace.py --binary target/release/mz` | PASS for version/help/source/MZX/standalone: each one exec, zero children, exit 0, empty PATH; zero W+X attempts in all five; two anonymous RW→RX mappings in each execution path |
| Selected crates with `RUSTC_BOOTSTRAP=1 RUSTFLAGS='-Zsanitizer=address -Cforce-frame-pointers=yes' cargo test --target x86_64-unknown-linux-gnu -p mozhi-mir -p mozhi-mzx -p mozhi-frontend -p mozhi-engine -p mozhi-optimizer --lib --tests` | **27 tests PASS** on latest source; std and generated instructions are not instrumented |
| Earlier ASan CLI integration | 17 PASS/1 shared-library test SKIP, predates latest additional tests; not substituted for current release integration evidence |
| Latest TSan `concurrent_first_calls_compile_once`, same isolated setup but `-Zsanitizer=thread` | **FAIL: exit 66, three race reports**, despite logical test assertion PASS; not a clean sanitizer pass |
| Earlier existing compatibility suites | Unified build 6, native build 15, Node native/NxMirror 22, npm packaging 4 PASS; not a complete all-language regression campaign |

The TSan reports involve OnceLock result publication, Code invocation and std test
channel synchronization. The local standard library was not rebuilt/instrumented;
this limits diagnosis, **not permission to suppress or dismiss the reports**.
An independent statistics-publication issue was corrected by deriving Ready/Failed
from the published OnceLock result instead of an early flag. TSan still reports
three warnings after that correction. No claim of race-free execution is made.

Local blockers to completing this investigation/platform gate: this environment
has no installed nightly/rust-src toolchain for rebuilt std, no native ARM runner,
and no ARM emulator. The workflow requests pinned nightly + rust-src and real ARM
hardware, but its existence is not a passing run. Instrumented-std results need
review before promoting this runtime. Generated native instructions themselves
are not instrumented by Rust ASan/TSan, even in that workflow.

## Reviewed small baseline (not performance parity)

`benchmarks/results/native-311-dev1/reviewed.json` is the latest measured binary;
`baseline.json` predates the statistics-publication/argument checks. All are raw
snapshots, not performance acceptance thresholds. `wx-process-trace.json` adds the
latest memory-transition evidence; trace addresses/temp paths vary by execution.

Linux x86-64, Intel Xeon 2.60 GHz, GLIBC 2.36, Rust 1.85.0, GCC 12.2.0.
20,000 integer LCG iterations, expected output **2323081781**. C uses unsigned32
wrapping, Mozhi exact i64 multiply/add and explicit modulo 2^32, Rust wrapping u32;
the observed sequence is equivalent, not an identical instruction/semantics cost.
One warmup and five deterministically shuffled CLI samples per engine, compilation
excluded, **18 verified CLI + 6 verified in-process runs**. CLI includes startup,
loading/JIT where applicable and output; in-process phases must not be compared
directly with CLI timings as a speedup.

| Measurement | Latest result |
|---|---:|
| Mozhi MZX CLI median | 2.061116 ms |
| C `-O3 -ffp-contract=off` CLI median | 1.077519 ms |
| Rust `-C opt-level=3` CLI median | 1.459127 ms |
| Frontend / encode / decode | 39.714 / 6.814 / 8.829 µs |
| Engine setup | 1.764 µs |
| First in-process run including lazy compile | 0.584862 ms |
| Lazy compile (subset of first run) | 10.943 µs |
| Warm in-process median | 0.554097 ms |
| MZX / native generated code | 464 / 1,076 bytes |
| Native CLI | 765,816 bytes |

No Rust-speed parity, 0.002 ms guarantee, representative suite speedup, or memory
usage gate is satisfied by this small startup-dominated workload. Peak RSS/GC/heap,
large workloads, before/after optimizer gates and both-architecture measurements
remain required. This baseline does not supersede the separate historical
500-million-iteration C-interpreter optimization report.

## Master-specification milestone status

| Milestone | Status, not an overall completion claim |
|---|---|
| A audit/design approval | Prior read-only audit delivered and incremental edits explicitly authorized; implementation deviates only as a documented experimental scalar slice |
| B native CLI | Working scalar CLI; full language, stdlib, package/app command parity **missing** |
| C typed MIR/verifier | Working bounded scalar MIR; heap/GC/closure/module/exception semantics **missing** |
| D MZX | Working deterministic draft with golden fixture; stable language/stdlib/compiler metadata, signing/trust and migration contract **incomplete** |
| E shared/embedded runtime | Working experimental ABI 1 C host + statically embedded Engine; stable extension ABI/audit **incomplete** |
| F first-architecture JIT | Working lazy x64 scalar code, W^X/quota checks; TSan, unwind/stack maps/profiler and security gates **open** |
| G second architecture | AArch64 emitter/cache management implemented; **runtime/platform validation not performed** |
| H embedded/AOT | Embedded standalone JIT works; **true AOT absent** |
| I distribution | Real x64 npm/deb staging/install tests; other native targets, stable public install/update route and complete notices/SBOM **incomplete** |
| J hardening/RC | Selected tests/ASan/mutation smoke executed; **TSan failing**, full fuzz/security/license review/signing/provenance/RC soak absent |
| K release | **Not started or authorized**; no 3.11.0 publication, tag, signing or release claim |

Next technical priorities are instrumented-std race investigation and real ARM
execution; then source/stdlib/module/heap compatibility in reversible verified
increments, true AOT and release engineering. Do not route existing programs into
this incomplete profile or rename failed/untested gates as completed milestones.
