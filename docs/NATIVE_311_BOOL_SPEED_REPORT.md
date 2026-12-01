# Mozhi 3.11.0 — measured native Bool-condition optimization

## Result

Implemented a narrow native-code optimization without changing version **3.11.0**:
verified Boolean truthiness no longer calls the general host truthiness helper.
On this native Linux x86_64 sandbox, the final paired run measured **1.10x–1.38x**
higher throughput for five warm loop workloads. These are workload-specific
measurements, not a claim of global speedup or equivalence to optimized Rust.

**Nanoseconds below are per complete source-loop iteration, not process startup,
compilation, a single arithmetic instruction or an entire script.** Native Mozhi
still has tagged values, stack slots, bounds/overflow handling and fuel checks.
No nanosecond process-startup claim is made.

## What changed and why it is safe

`compiler/backend/native/src/lib.rs` now recognizes `Inst::Truthy(dst, src)`
when the verified source slot is `Type::Bool`, on both x86_64 and AArch64:

- Distinct slots: copy the existing Boolean value's two words using the existing
  backend copy emitter instead of setting up and invoking the general helper.
- Same slot: emit no instructions for that identity operation.
- Number and String source slots: retain the existing checked helper unchanged.

The MIR verifier and native value producers guarantee canonical Bool bits 0/1
and tag 2. Converting a Bool to truthiness is therefore the identity operation
and cannot fail. Numeric truthiness (including signed zero/NaN), String lookup,
arithmetic overflow/promotion, signed comparisons, division/remainder and error
paths retain their implementations. No host helper is removed for other types.

All existing per-basic-block fuel ticks remain. No loop is skipped or replaced
with a precomputed result, no fuel accounting is weakened, and no global
register allocation or unboxed numeric assumption is introduced. The optimization
works at normal O0 as well as after existing O1 passes. Evaluation order, runtime
ABI 1, MZX 1.0 and Linux W^X/icache machinery are unchanged.

## Changed/added files for this task

- `compiler/backend/native/src/lib.rs`: Bool fast path and two backend tests.
- `runtime/engine/tests/mir_differential.rs`: direct-MIR runtime regression test
  covering alias/non-alias destinations and numeric/string fallback truthiness.
- `benchmarks/native311_bool.py`: paired native worker driver with nanosecond units,
  output/fuel validation and randomized order.
- `benchmarks/native/bool_truthiness_before.patch`: reverse patch reconstructing
  the exact pre-optimization backend in a separate source copy, including prior
  uncommitted backend work. Do not apply it to discard work in the active checkout.
- `benchmarks/results/native311-bool-truthiness/{probe,paired,validation}.json`:
  small retained raw measurement and correctness records.
- This report and a link in `benchmarks/README.md`.

Existing stdin/language/docs/compiler changes were preserved. No commit, push,
PR, Actions dispatch, release or package publication was performed for this task.
Installed binaries and published immutable versions have not been replaced.

## Measurement method

Both binaries use the same existing Rust benchmark worker
`runtime/engine/examples/native311_integer_bench.rs`, toolchain, release build
settings and workload source. The before worker was compiled before editing the
backend; its exact source was saved first. Separate target directories keep the
baseline binary independent of the updated backend. The host toolchain is
Rust/Cargo 1.100.1 with system GNU BFD linker, using:

```text
RUSTFLAGS=-C linker=cc -C link-self-contained=-linker -C link-arg=-fuse-ld=bfd
```

The source programs use native O0, not compile-time computed answers. Each worker
retains its Engine/JIT code, reports setup and first-run/JIT separately, and checks
expected output and exact basic-block count on every run. Timed measurements are
inside the worker around `Engine::run`, not Python subprocess startup.

Final run: **2,000,000 iterations**, **3 warmups**, **21 paired samples** per
workload, order randomized with seed 311. No startup subtraction. Both worker
metadata and source equality are checked; independently derived expected counts
are `2*n+3` blocks, or `4*n+3` for the branch-heavy comparison workload. Helpers
are still needed elsewhere; this does not demonstrate pure Rust performance.

The driver works on native Linux x64 or ARM64 workers. It does not detect an
emulator pretending to be native; do not supply emulated timings as hardware
performance evidence.

```sh
python3 -B benchmarks/native311_bool.py \
  --before /absolute/path/to/before-worker \
  --after /absolute/path/to/after-worker \
  --iterations 2000000 --warmups 3 --samples 21 \
  --output target/native311-bool-paired.json
```

Worker build command for each matching source copy:

```sh
cargo build --offline --locked --release -p mozhi-engine \
  --example native311_integer_bench
```

Use separate source/build directories to construct a baseline with the reverse
patch; never reset or overwrite the active worktree to obtain a before binary.
The driver's output path must not already exist, preserving prior evidence.

## Final measured warm medians — x86_64 only

| Workload | Before ns/iteration | After ns/iteration | Before / after |
| --- | ---: | ---: | ---: |
| Add + loop control | 10.28 | 8.16 | 1.260x |
| Subtract + loop control | 10.26 | 8.14 | 1.260x |
| Multiply + loop control | 10.56 | 8.17 | 1.292x |
| Comparison + branch + increment | 19.65 | 14.21 | 1.383x |
| LCG + remainder + loop control | 18.40 | 16.78 | 1.097x |

Each iteration contains multiple MIR/native operations and fuel checks. These
numbers cannot be labeled ns per addition or ns per function call. The LCG still
uses its existing remainder helper, so less of its total cost is affected.

An earlier probe is retained too: its ratios ranged 1.154x–1.410x. The final
confirmation is the table above, **not** a selection of the best probe numbers.
Both contain raw samples, binary identities, first-JIT metadata and code sizes.
Shared sandbox scheduling can affect these results; do not generalize beyond
these cases or infer a stable nanosecond SLA. No fresh CLI-startup improvement or
Rust-versus-Mozhi parity measurement is claimed.

## Correctness and protection validation

| Check on final code | Result |
| --- | --- |
| Rust workspace `cargo test --offline --locked --workspace --all-targets` | **47 passed, 0 failed, 1 existing ignored** |
| New backend tests | **2 passed**; Bool helper-address independence and same-slot zero-code identity on both target emitters; Number/String still depend on checked helper |
| New direct-MIR regression | **1 passed**; true/false, aliases, integers, signed zero, NaN, empty/nonempty UTF-8 strings, O0/O1, MZX roundtrip, repeated Engine runs and fuel/output denial |
| Native integration with isolated C reference | **26 passed, 0 skipped** |
| Native stdin suite | **21 passed** |
| Offline documentation suite | **2 passed** |
| Standalone/strip suite | **6 passed** |
| Native npm/deb local package suite | **6 passed**, no publication |
| Bounded seeded mutation smoke | **1,000 cases**, seed 311, no crash (not coverage-guided certification) |
| Native syscall trace | **5 modes passed**, no W+X mapping attempt and no child processes; expected RW-to-RX JIT publication |

Existing arithmetic differential and integer edge tests remain green. The shared
runtime and emitted numeric/overflow helpers were not changed.

**ARM64:** code generation/unit assertions cover AArch64 output. There was no
new ARM64 hardware execution, cross-build, emulation or performance measurement
for this optimization. Prior ARM CI does not validate the new change. No new
sanitizer result is claimed. Validate on native ARM before making ARM speed claims.

Exact backend source fingerprints and aggregate counts are in `validation.json`.
Large developer binaries/build logs remain under ignored
`interpreter/build/native311-bool/`; they are disposable, not committed artifacts.
Raw small JSON records in `benchmarks/results/native311-bool-truthiness/` preserve
the measured evidence across sessions.

## Remaining work

This optimization does not implement the still-pending native shell/HTTP/JSON/
Base64/fs/dynamic-language phases. It does not turn standalone lazy JIT into AOT
or implement whole-program type specialization. Larger speed changes require
separate profiles, proofs and controlled measurements. The immediate next
validation is native ARM64 correctness/performance and repeated measurements on
a controlled machine, not relaxed overflow checks, reduced fuel accounting or
an unsupported claim of universal Rust speed.

## Subsequent native ARM correctness validation

After the user authorized commit/push, source commit
`0813a6a5c5ed7ece8c2737edbcb05f79d24de790` passed the native x64 and native ARM64
validation/build jobs in [Actions run 46242944882](https://github.com/crossberry-in/mozhi/actions/runs/46242944882),
using Rust 1.85.0. This supersedes the earlier local-only ARM correctness status.
**No ARM performance measurement was run**; the ns/iteration figures remain
x86_64-only. Staged candidates are not a public package update; see
[installer update status](MZ_INSTALLER_REPORT.md).
