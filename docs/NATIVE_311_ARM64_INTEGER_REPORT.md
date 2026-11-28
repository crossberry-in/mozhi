# Mozhi 3.11.0 — ARM64 integer fast paths, Phase 1

## Status and scope

**Implemented locally, NOT yet validated on actual ARM64 hardware. Native ARM64
before/after timings are blocked by unavailable hardware access. No ARM speedup
is claimed. No commit, push, publication, installation or CI dispatch was done.**

Base commit: `3ab993f` on `arena/5489fe5b-mozhi`. Version remains **3.11.0**;
MZX 1.0/runtime ABI 1 are unchanged. Pre-existing unrelated working-tree changes
were preserved. Only Phase 1 is implemented: integer add/sub/mul and six numeric
comparisons on AArch64. No fuel changes, register allocation, AOT or unrelated
optimization. The x86_64 emitter and runtime implementation are unchanged.

## Hardware-verification follow-up: access blocked

The requested hardware-verification phase was attempted by checking the execution
environment and available connection configuration. Actual results this turn:

```text
$ uname -m
x86_64
$ uname -sr
Linux 6.1.158+
$ target/release/mz --version
Mozhi 3.11.0 (experimental native)
```

No SSH configuration directory or ARM64/remote/runner connection environment
variable names were exposed to this sandbox. No accessible ARM execution endpoint
was identified. This does not establish that the user's ARM machine is absent;
it means its execution interface has not been provided here. No remote host was
probed and no authentication credentials were requested or inspected.

Both preserved before/after CLI files inspect as AArch64 PIE ELF executables,
which is **file inspection only, not execution**. Baseline recovery is not the
blocker: the saved helper-only backend matches the pre-Phase-1 committed source:

```sh
git show 3ab993f:compiler/backend/native/src/lib.rs | sha256sum
sha256sum interpreter/build/arm64-int-phase1/before/backend.rs
```

Both report SHA256
`c1e4a49935e9b636bb15ceb3f1db6cec6f99c7851627f4707d1aefbc8374102f`.
The saved old ARM CLI remains at
`interpreter/build/arm64-int-phase1/before/mz-aarch64`; the current cross-built CLI
is `target/aarch64-unknown-linux-gnu/release/mz`. Neither has been run on hardware
in this follow-up. The baseline benchmark worker can be rebuilt from the exact
source using the commands below; the preserved host baseline worker is x86_64.

**Hardware verification: BLOCKED. ARM regression execution: NOT RUN. Native ARM
raw timings, medians and percentage changes: NOT AVAILABLE.** No previous x86_64
or emulated results are reclassified as hardware evidence. The reproduction
command below now explicitly requests **30 measured samples per version/workload**
after warm-ups. The earlier 25-sample x86_64 control remains historical evidence,
not compliance with this new hardware measurement requirement.

Only this report was changed during the hardware-access check. All source changes
were preserved; no optimization, commit, push or CI dispatch was performed. The
next step requires an ARM-backed workspace or an explicitly available authorized
ARM execution interface; alternatively, the user can run the documented commands
on their device and supply the raw report and test logs. Record `uname -m`, CPU
model (`lscpu` or `/proc/cpuinfo`), `rustc --version --verbose`, build flags, before/
after source IDs and binary SHA256 alongside those results. No speedup is claimed.

## User-run hardware handoff

The user selected running the verification on their ARM64 device and returning
results. Prepared `mozhi-3.11.0-arm64-phase1-source.tar.gz` as a downloadable
source handoff (generated under ignored interpreter/build, not committed).
It contains current working-tree sources, the recovered helper-only baseline
workspace, identical benchmark worker sources, SHA256 manifests, build identities,
and `run-verification.sh`. It does not require a push to transmit the uncommitted
implementation and does not overwrite an existing checkout or installed mz.

After extracting on the device, the exact entry commands are:

```sh
cd mozhi-arm64-phase1
sha256sum --check SOURCE-SHA256.txt
uname -m
rustup run 1.85.0 bash ./run-verification.sh
# Or: bash ./run-verification.sh, with an already configured native Rust toolchain.
```

The script requires Linux aarch64, compiles both versions with identical explicit
release flags, records compiler/CPU/binary identities, runs the relevant native
regressions and uses the existing benchmark harness with 10M iterations, three
warm-ups and **30 measured samples for EACH version/workload**. It produces a
result archive containing raw timings, medians, percentage changes, code sizes,
command statuses and logs; partial failures are preserved, not relabeled passes.
The README lists prerequisites and asks the user to confirm native hardware rather
than instruction emulation. Source/code and fuel behavior are not changed.

Local handoff checks: shell syntax, embedded Python syntax, checksum/archive
integrity and the x86_64 refusal guard. These are preparation checks only.
**Device tests and native ARM measurements are still pending receipt of results.**
The generated handoff files are the only additions besides this report in this
follow-up; all existing source modifications remain untouched, with no commit,
push, new optimization or CI dispatch.

## Implementation

`compiler/backend/native/src/lib.rs`, ARM64 `E::binary`:

1. Read both value tags; OR them and branch to the old helper if either is not
   integer tag 0.
2. Load both signed i64 operands into caller-saved x9/x10.
3. ADDS/SUBS calculate into x11 and branch on signed overflow (V).
4. MUL calculates the low half into x11; SMULH calculates the signed high half
   into x12. The product fits i64 exactly iff the high half equals `x11 ASR 63`.
   A mismatch takes the old multiplication helper.
5. Comparisons use CMP plus CSET with EQ/NE/LT/LE/GT/GE signed conditions, and
   store tag 2 for Bool. Successful arithmetic stores integer tag 0.
6. Write destination only after tag/overflow checks; then skip the slow path.
   This preserves left/right/all-operand destination aliases. Slow paths read
   original slots, not partially overwritten results.
7. Float/mixed operands, overflow, division and remainder use the exact prior
   checked helper call sequence, including status/error return handling.

Local branch fixups are separate from existing whole-function CFG relocation.
No Context/Value layout changes, new runtime imports or CPU extension requirements.
The emitter uses only caller-saved x9..x12. Existing preserved x19/x20/x21,
FP/LR, SP alignment, outgoing argument area, block tick calls, and epilogue remain
unchanged. Runtime RW-to-RX protection and ARM instruction-cache flush code were
not modified. Division/remainder semantics, numeric promotion, output/fuel/depth
limits and panic boundaries were not removed or weakened.

## Changed files for this task

- `compiler/backend/native/src/lib.rs`: implementation and 3 targeted structural
  tests (guards/overflow branches, signed comparison conditions, unchanged div/rem).
- `compiler/backend/native/examples/arm64_integer_probe.rs`: test-only fixture
  exporter with arithmetic aliases and comparisons; no runtime feature switch.
- `runtime/engine/tests/mir_differential.rs`: expanded edge/alias/mixed arithmetic
  matrix and new six-comparison differential test, including fuel/output denial.
- `tests/native311_arm64_emulation_test.py`: optional independent Unicorn tests;
  no production dependency or interpreter fallback.
- `runtime/engine/examples/native311_integer_bench.rs`: identical before/after
  retained-engine worker; explicit allowed fuel, exact output/block checks,
  first/JIT/warm timing and generated size; optional non-executing ARM layout mode.
- `benchmarks/native311_arm64.py`: randomized before/after worker coordinator,
  independent output oracles, raw samples/medians, platform guard and metadata.
- `tests/native311_arm64_benchmark_test.py`: benchmark oracle/refusal tests.
- `compiler/main/src/help.rs`, `docs/native311/{index,jit,arm64-integers}.md`:
  embedded offline help, executable example, fallback/errors/limits/status.
- `benchmarks/results/native311-arm64-phase1/`: small validation metadata, raw
  x86_64 control measurements and ARM emitted-code sizes, not ARM timings.
- This report.

## Executed validation

Host: Linux x86_64; Rust 1.85.0. All listed tests were actually executed locally.

| Check | Result |
| --- | --- |
| Locked/offline release CLI and engine build | pass |
| Workspace/all-targets Rust tests | 37 passed, 1 pre-existing optional fixture test ignored |
| Native integration, including 3.10 reference differential cases | 26/26 passed |
| Offline docs/examples, including new ARM integer example | 2/2 passed |
| Standalone/GNU-strip regressions | 6/6 passed |
| Packaging/offline installation tests | 6/6 passed |
| Benchmark oracle/platform-guard tests | 3/3 passed |
| Bounded mutation smoke | 2,000 cases completed (seed 311; not coverage-guided) |
| Runtime trace: version/help/source/MZX/standalone | one initial exec each; no children or RWX attempts |
| ASan backend/engine/differential suite, prebuilt stdlib | 14 tests passed |
| Actual AArch64 cross compilation (CLI/engine/benchmark worker) | pass; not execution |
| Actual ARM64 hardware execution | NOT RUN — unavailable |
| Native ARM64 before/after benchmark | NOT RUN — unavailable |

The expanded native runtime tests execute host-selected machine code: on this
host that is x86_64, not ARM64. They will exercise ARM code on a native ARM runner.
ASan does not instrument hand-emitted instructions, and these local ASan tests do
not constitute instrumented ARM execution.

### Independent AArch64 instruction execution

Using test-only Unicorn 2.1.4 on x86_64, executed **14,112 cases against the new
ARM64 machine code** and another **14,112 against the captured old helper-only
emitter**. 32 fixtures span add/sub/mul/div/rem and six comparisons, distinct/left/
right/all arithmetic destination aliases, and identical comparison inputs.

The 21-value Cartesian input set includes positive/negative values, zero,
INT64_MIN/MAX and adjacent bounds, signed multiplication fit/overflow boundaries,
integers above 2^53, +0.0/-0.0, positive/negative fractions, infinities and NaN.
An independent Python numeric oracle supplies imported helper semantics. Tests
verify output bits/tags (NaN classification), error status, successful fast-path
helper bypass, mandatory slow-path calls, original operands at helper entry,
one unchanged tick per straight-line fixture, SP restoration and preserved
x19/x20/x21/FP registers.

These tests execute real emitted A64 instructions in an emulator, but imported
helpers are test hooks, not the full ARM Rust runtime. They are NOT native ARM
hardware verification and emulator timings are intentionally not reported.

## Benchmark workloads and helper traffic

Same O0 source is used before/after, with 10,000,000 iterations. Expected output
is independently checked by Python, checked within each worker, and checked on
every warm-up/sample. Setup, first execution/JIT and retained-engine warm timing
are separate. Existing fuel accounting stays enabled with fuel 100,000,000,
inside the runtime's existing hard limit; the default 10M fuel is insufficient
for 10M loop iterations and was not disabled or silently bypassed.

| Workload | Expected stdout (newline terminated) | Before helpers/iteration | After helpers/iteration | Fuel blocks/run |
| --- | --- | ---: | ---: | ---: |
| Addition (`x += 3`, start 7) | `30000007` | 6 | 3 | 20,000,003 |
| Subtraction (`x -= 3`, start 7) | `-29999993` | 6 | 3 | 20,000,003 |
| Multiplication (`x *= -1`, start 7) | `7` | 6 | 3 | 20,000,003 |
| Comparison (`if i < n`, increment checksum) | `10000000` | 10 | 6 | 40,000,003 |
| Existing LCG recurrence, 10M steps | `2950074261` | 8 | 4 | 20,000,003 |

Helper counts are **static O0 source/CFG derivations for non-overflow integer
iterations**, not native hardware profiler counts. They include arithmetic,
comparison, Truthy and fuel tick calls; exclude once-per-run initialization/Print.
Remaining LCG per iteration: remainder + Truthy + two ticks. Multiplication's
negative step is initialized outside the loop, so Neg is not a per-iteration call.
Code retains all slow-path call sites, so counting BLR instructions in the binary
alone does not measure dynamically taken helper calls. Independent instruction
emulation verifies bypass/fallback for individual operations.

### Generated ARM64 machine-code sizes

Actual ARM emitter output, inspected on the host without executing ARM code;
all functions combined, including cold helper paths and unchanged checks:

| Workload | Before bytes | After bytes | Increase |
| --- | ---: | ---: | ---: |
| Addition | 1,132 | 1,280 | 148 |
| Subtraction | 1,132 | 1,280 | 148 |
| Multiplication | 1,224 | 1,380 | 156 |
| Comparison | 1,436 | 1,644 | 208 |
| LCG | 1,412 | 1,612 | 200 |

This is a real code-size regression/tradeoff: fast/slow diamonds enlarge code.
Instruction-cache impact and overflow-heavy runtime impact are unmeasured on ARM.

### Raw timings: x86_64 control ONLY, not ARM performance

`benchmarks/results/native311-arm64-phase1/host-control-10m.json` retains all
25 samples per engine/workload, binary hashes, CPU details, first/JIT times,
source fingerprints, outputs, sizes and exact block counts. Two warm-up runs;
randomized paired order, seed 311; compilation/setup excluded from warm timings.
This final control was run without concurrent test/build work by the agent, but
on a shared virtualized host, not an isolated performance machine.

| Workload | Before warm median seconds | After warm median seconds |
| --- | ---: | ---: |
| Addition | 0.102900140 | 0.103319575 |
| Subtraction | 0.109397143 | 0.107001798 |
| Multiplication | 0.106864385 | 0.106876368 |
| Comparison | 0.196962613 | 0.197098912 |
| LCG | 0.242504023 | 0.242398635 |

The x86_64 emitter was unchanged and generated sizes match before/after on this
host. Small timing variations are not evidence of an ARM improvement or a proven
runtime regression. No ARM speedup ratio is produced for host-control mode.
The requested native ARM raw timings/medians remain missing, not estimated.

## Reproduction and outstanding native ARM gate

On a real Linux AArch64 host with Rust 1.85.0 and the current uncommitted working
tree available, build the same benchmark worker against both versions without
switching/creating branches or altering this working tree:

```sh
# Baseline is the exact pre-Phase-1 commit. Extract only to a fresh temp directory.
before=$(mktemp -d)
git archive 3ab993f | tar -x -C "$before"
cp runtime/engine/examples/native311_integer_bench.rs "$before/runtime/engine/examples/"
CARGO_TARGET_DIR="$before/target" cargo build --locked --offline --release \
  --manifest-path "$before/Cargo.toml" -p mozhi-engine --example native311_integer_bench
cargo test --locked --offline --workspace --all-targets
cargo build --locked --offline --release -p mozhi -p mozhi-engine
cargo build --locked --offline --release -p mozhi-engine --example native311_integer_bench
MOZHI_311_BIN="$PWD/target/release/mz" \
MOZHI_311_LIB="$PWD/target/release/libmozhi_engine.so" python3 -B tests/native311_test.py
MOZHI_311_BIN="$PWD/target/release/mz" python3 -B tests/native311_standalone_test.py
MOZHI_311_BIN="$PWD/target/release/mz" python3 -B tests/native311_docs_test.py
python3 -B benchmarks/native311_arm64.py \
  --before "$before/target/release/examples/native311_integer_bench" \
  --after target/release/examples/native311_integer_bench \
  --iterations 10000000 --warmups 2 --samples 30 --output /tmp/arm64-phase1-fresh.json
```

Do NOT use --allow-host-control for the hardware acceptance run. Retain raw
samples/hardware/compiler details and review slow-path, small-loop and cold-JIT
regressions before accepting. Existing native Actions workspace tests will pick
up the new Rust tests after a future explicitly authorized push; no such push or
run has occurred for Phase 1. Previous green ARM Actions runs predate this change.

Optional host-side instruction tests (not required to run Mozhi):

```sh
cargo run --locked --offline -p mozhi-backend-native --example arm64_integer_probe -- /tmp/arm64-fixtures-fresh
# Install test-only unicorn==2.1.4 in an isolated test environment first.
MOZHI_ARM64_FIXTURES=/tmp/arm64-fixtures-fresh python3 -B tests/native311_arm64_emulation_test.py
python3 -B tests/native311_arm64_benchmark_test.py
```

## Remaining limitations

- Actual ARM64 correctness execution and native before/after timing are required
  before declaring this task's hardware/performance gates complete. The sandbox
  is x86_64; no ARM machine/remote execution endpoint was available. Respecting
  the no-commit/no-push instruction prevents sending this uncommitted fix to the
  existing ARM Actions runner in this turn.
- Emulation cannot establish Linux ARM ABI/library/OS/cache behavior end to end.
- Code gets larger; overflow/float-heavy programs execute extra guards before
  the same helper, potentially regressing. No ARM runtime regression claim can
  be made without native measurements of those workloads.
- Fuel/Truthy/remainder/helper overhead and stack slots intentionally remain.
- No change to language support, MZX, runtime ABI, native memory security model,
  publication state or exact version 3.11.0.
