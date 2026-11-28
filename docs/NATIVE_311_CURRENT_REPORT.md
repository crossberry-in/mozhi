# Mozhi 3.11.0 — current implementation and release status

> Standalone stripping update: see [the new fix report](NATIVE_311_STANDALONE_REPORT.md).
> Commit `fab6ce8` passed native x86_64/ARM64 CI run `46165782466`;
> earlier evidence below predates that fix.

2026-11-27. Version target and active native crates/CLI/npm candidate: **3.11.0**.
**Unpublished, experimental, not a completed full-native language release.**
This report supersedes the historical `e3ba950` checkpoint, without rewriting its
old evidence or relabeling the published 3.10 package. The user has subsequently
authorized pushing this increment and running Actions. See the latest
[CI/install status](NATIVE_311_CI_STATUS.md). Pre-existing documentation/benchmark
edits were retained. See [audit/checklist](NATIVE_311_WORK.md).

## Implemented changes

- Exact 3.11.0 in seven active native crate manifests, Cargo.lock, workspace
  metadata, CLI and staged npm/deb candidates. Format 1.0 and runtime ABI 1 stay
  independently versioned. The old golden MZX fixture still verifies byte-for-byte.
- Native `else if` matching existing syntax; chain nesting is bounded even without
  braces. Negative syntax/type/name and excessive-depth tests execute.
- C-style `for init; condition; increment { ... }` with optional clauses, loop-local
  new initializer bindings, nested loops, continue-to-increment and break-to-exit.
  Deliberate typed-profile restriction: explicit condition must be Bool. Numeric
  truthy C-for conditions, for-in and range objects remain unsupported/rejected.
- x64 native signed integer add/sub/multiply and six comparisons. Both operand
  tags are guarded. Overflow and float operands use unchanged checked helpers;
  division/remainder remain helpers. Writes happen only after overflow checks,
  preserving aliased operands on slow paths. No register allocator, SSA, inlining
  or ARM arithmetic optimization is claimed. Stack slots still retain values.
- 30 offline documentation topics embedded in the executable and copied into npm
  `docs/`. Covers beginner/intermediate/advanced usage and explicitly unsupported
  feature areas. `mz help TOPIC`, unknown-topic diagnostics, fixed aliases including
  `mz help for`, and 12 executable source examples with expected output.
- Native main-name npm template `npm/native-package.json` and `--primary` staging;
  native `bin/mz`, both aliases, ELF/GLIBC/dependency checks, local docs, notices,
  checksums and an explicitly incomplete SBOM. No JS language engine/launcher,
  shell, GCC/Rust compilation or downloads during normal execution.
- `private:true` blocks accidental publication of incomplete candidates. This is
  intentional release gating, not an npm release. Main-name candidate declares
  only the actual native runner's Linux/CPU/GLIBC tuple, not universal support.

Unchanged MIR optimizer: verified local constant-copy/truthiness propagation,
constant branches and unreachable-block pruning at O1; O0 remains default. New
language control flow lowers into the existing verified MIR/ABI, not a new VM.
No managed-heap/GC, stdlib, filesystem/network/concurrency capability was added.

## Compatibility findings and missing language support

The new Rust path is not a replacement for all of 3.10 yet. Collections, dynamic
strings/string operators, null, Bool/String-returning user functions, closures,
modules/packages/apps, generics, objects/enums, exceptions, async/threads, native
stdlib integration and AOT remain missing. Existing C/Node paths were not deleted,
relabeled as Rust, or silently used as fallbacks.

A newly exercised **pre-existing** C discrepancy remains open: overflow in
`x += y` returns a promoted value without updating the binding, whereas `x=x+y`
updates it. The native lowering has always desugared compound arithmetic and
updates the binding. The C reference also rejects a direct MIN literal even though
`(-9223372036854775807-1)` yields MIN. Differential edge tests use the equivalent
ordinary expression, and a separate 810-case direct-MIR matrix compares aliased
native arithmetic with the pre-existing checked native helper behavior. These
findings are NOT hidden under a full compatibility claim; the legacy code was
left untouched. Undefined/buggy legacy edges need explicit migration decisions.

The docs initially used two unsupported non-Bool negations; executable-example
validation caught them. They were corrected to documented supported forms rather
than changing established `!` semantics to make an example pass.

## Executed tests (latest source)

Commands use isolated Cargo/Rust 1.85.0 locally. For normal installed tools:

| Command | Actual outcome |
|---|---|
| `cargo build --offline --locked --release -p mozhi -p mozhi-engine` | PASS, Linux x64 |
| `cargo test --offline --locked --workspace --all-targets` | **32 tests PASS**; scaffold crates with no tests do not prove features |
| `MOZHI_311_BIN="$PWD/target/release/mz" MOZHI_311_LIB="$PWD/target/release/libmozhi_engine.so" python3 -B tests/native311_test.py` | **26/26 PASS**, no skips |
| `python3 -B tests/native311_docs_test.py` | **2/2 PASS**: 30 topics, aliases, unknown paths, 12 examples × O0/O1 × source/MZX = 48 verified program runs, outside checkout/empty PATH |
| `python3 -B tests/native311_package_test.py` | **6/6 PASS**: real main-name and target tarballs, dry-run/content audit, clean/offline/prefix/global/lockfile installs, version/help/docs/build/source/MZX, wrong-platform rejection, missing-bin failure and extracted Node-free deb |
| `python3 -B tests/native311_fuzz_smoke.py --binary target/release/mz --cases 2000` | PASS, seed 311, 19 accepted valid inputs; bounded mutation smoke, NOT coverage-guided fuzzing |
| `python3 -B tests/native311_trace.py --binary target/release/mz` | 5 native paths PASS, each one exec/no children/exit 0, empty PATH; zero W+X attempts and RW→RX finalization observed |
| Selected five crates, `RUSTC_BOOTSTRAP=1 RUSTFLAGS='-Zsanitizer=address -Cforce-frame-pointers=yes' cargo test --target x86_64-unknown-linux-gnu ... --lib --tests` | **28 tests PASS**; std/generated instructions not instrumented |
| Same ASan flags, build `mozhi`, run `tests/native311_test.py` with ASan BIN and absent shared LIB override | 26 run, **25 PASS/1 shared-library SKIP**; current release shared library separately passed above |
| `python3 -B tests/unified_build_test.py` | **6 PASS** |
| `python3 -B tests/native_build_test.py` | **15 PASS** |
| `python3 -B tests/npm_package_test.py` | **4 PASS**, legacy packaging still works |
| `node --test tests/native_package.test.js tests/nxmirror.test.js` | **22 PASS** |
| `-Zsanitizer=thread ... cargo test --target x86_64-unknown-linux-gnu -p mozhi-engine --lib concurrent_first_calls_compile_once` | **FAIL, exit 66, three TSan reports**, even though logical assertion passes |

The Rust direct-MIR tests include 128 seeded O0/O1 first/warm programs (512 runs)
and 810 alias/overflow/float/zero-divisor instruction selections. The latter tests
codegen against existing checked helpers, not an independent semantic oracle;
the former uses independent bounded integer arithmetic.

TSan is unsuppressed. Uninstrumented std limits diagnosis but does not establish
false positives. The pinned rebuilt-std sanitizer workflow and native ARM job
remain unexecuted for this source. The environment lacks a nightly/rust-src toolchain
and actual ARM hardware. Generated instructions need additional targeted tooling;
Rust sanitizers do not automatically instrument them. The entire repository/live
network/full-language/long-duration fuzz/security suite has NOT been certified.
No race-free, sandboxed, full-language or release-ready claim is made.

## Benchmark evidence and limits

Raw data: `benchmarks/results/native-311-exact/`. `before.json` was measured before
changes. `final-5.json` uses the same 20,000-iteration LCG and one warmup/five CLI
samples per engine; `final-25.json` adds meaningful nearest-rank CLI p95. Both use
GCC 12.2 `-std=c11 -O3 -ffp-contract=off`, Rust 1.85 `--edition=2021 -C opt-level=3`,
Linux x64/Xeon 2.60 GHz/GLIBC 2.36. Expected output 2323081781 verified each run.
C/Rust use wrapping u32; Mozhi exact i64 plus modulo yields the same sequence but
has different checked dynamic semantics. Compilation is measured separately.

| Measurement | Before / 5 samples | Final / 5 samples |
|---|---:|---:|
| MZX CLI median | 2.071833 ms | 1.889751 ms |
| C CLI median | 1.080819 ms | 1.063450 ms |
| Rust CLI median | 1.327546 ms | 1.290183 ms |
| Native warm median (5 separate in-process samples) | 0.549047 ms | 0.496196 ms |
| First run including compile | 0.572440 ms | 0.500681 ms |
| JIT compile, subset of first run | 10.385 µs | 12.520 µs |
| Frontend | 36.598 µs | 60.607 µs |
| MZX encode / decode | 6.684 / 8.677 µs | 6.770 / 8.994 µs |
| Engine setup | 1.798 µs | 1.930 µs |
| Code / MZX bytes | 1076 / 464 | 1365 / 464 |
| CLI bytes (also adds bundled docs) | 765816 | 798480 |

Final 25-sample CLI median/p95: MZX **1.873589/1.979649 ms**, C
**1.068624/1.297684 ms**, Rust **1.261480/1.492995 ms**; 78 verified CLI runs.
Each harness run separately verifies six first/warm in-process runs. Intermediate
raw runs are retained, including noisier warm results; these tiny measurements do
not establish a robust general speedup, C/Rust parity, parser regression threshold,
or a 0.002ms promise. Frontend/compile phases have too few samples for p95.
Function-heavy, memory-intensive, startup-only and broad workloads remain open.
Memory/GC benchmarking cannot certify unimplemented collections/heap behavior.

Reproduce with `cargo build --release -p mozhi-engine --example native311_bench`
and `python3 -B benchmarks/native311.py --samples 25 --output target/fresh.json`.

## npm publication and local artifact

Registry checks at start returned HTTP 404 for exactly 3.11.0 of main and both
Linux target names. This is not authentication/ownership verification. Ownership
was not tested because required technical release gates already fail. No npm
publish, alternate version, unpublish, token handling or GitHub release occurred.
No public 3.11.0 package URL/install success is claimed.

Locally packed and independently clean-installed main-name artifact:
`release-assets/native311-exact/package/crossberryweb-mozhi-3.11.0.tgz`
(ignored generated artifact, Linux x64 GNU only, **private:true**).
366469 packed bytes / 855422 unpacked bytes, 39 files including 30 local manuals.
No JS/Rust/C/shell source, keys or lifecycle scripts in the tarball.
SHA256: `1da90321db01ea03eb0a91911f2023e6b1ba08068931dc93ec354ef374ae1e75`.
Exact content audit and installed command evidence are in
`benchmarks/results/native-311-exact/package-validation.json`.

After downloading the local tarball, test without replacing a global install:

```sh
mkdir mozhi-311-test && cd mozhi-311-test
npm install --ignore-scripts /absolute/path/to/crossberryweb-mozhi-3.11.0.tgz
./node_modules/.bin/mz --version
./node_modules/.bin/mz help
./node_modules/.bin/mz help for
```

Publication blockers: missing full language/runtime compatibility; failed TSan;
no actual ARM verification; incomplete SBOM/license/security/provenance/signing;
unexecuted complete test/benchmark/RC gates; authenticated package ownership not
yet checked. Next actions are to resolve those gates, recheck exact 3.11.0
availability/ownership, explicitly clear the private guard only after review and
successful required tests, then publish ONLY 3.11.0 through an authorized session.
No different version is an acceptable workaround.

## Changed file inventory for this increment

Modified: root `Cargo.toml`, `Cargo.lock`; the seven native crate manifests under
`compiler/{main,mir,mzx,frontend,backend/native,optimizer}` and `runtime/engine`;
`compiler/{main,frontend,backend/native}/src/*.rs` (existing main/lib files);
`runtime/engine/tests/mir_differential.rs`; `scripts/native311_package.py`;
`benchmarks/native311.py`; `tests/native311_{test,package_test}.py`;
`.github/workflows/native-311.yml`; `docs/NATIVE_311{,_DESIGN,_IMPLEMENTATION}.md`.
Created: `compiler/main/src/help.rs`, `docs/native311/*.md` (30 topics),
`npm/native-package.json`, `tests/native311_docs_test.py`, this report and
`docs/NATIVE_311_WORK.md`, raw `benchmarks/results/native-311-exact/*`.
Deleted: none. Pre-existing 14 modified documentation files and 12 historical
benchmark files remain unrelated/unmodified by this increment. HEAD remains
`e3ba950` at the validation checkpoint; the subsequent authorized push and CI/install
work is recorded separately in NATIVE_311_CI_STATUS.md.
