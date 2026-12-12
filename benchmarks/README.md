# Verified runtime benchmarks

For the end-to-end Mozhi/Python/C/Rust loop chart see
[polyglot/](polyglot/) (checksum-verified, CI-reproduced on x86_64 and
ARM64); this directory's harness below additionally verifies every sample
against a Rust reference and supports before/after optimization pairs.

This suite compares **optimized Rust (`rustc -O`)**, Python, the C interpreter,
and (optionally) the precompiled Rust bytecode VM. It never substitutes cached
benchmark answers or invents timings. Existing `bench/` scripts are retained;
this harness adds Rust references, stricter validation, separate compilation
measurements, raw samples and machine-readable reports.

The `mozhi-fast` binary paths below are **contributor-only VM tooling**.
Users install one Mozhi CLI (`mozhi` / `mz`) and build through `mz build`;
the npm 3.10.0 release does not require a separate compiler installation.
See [the single-CLI architecture](../docs/SINGLE_CLI.md).

## Build a controlled before/after pair

Requires Python 3.11+, Rust, make, a C compiler, SQLite development headers and
library. The standalone Rust VM has no third-party crate dependencies.

```sh
# Use the pre-optimization runtime files; preserve all other current source.
python3 benchmarks/build_pair.py --baseline-ref 332619a \
  --output interpreter/build/performance-pair
```

This copies source into a temporary build directory and replaces **only**
`interpreter/src/object.cpp` and `mozhi-fast/src/vm.rs` in the before build with the
specified Git version. It never checks out, resets, or overwrites your worktree.
Both binaries otherwise use the same current source. Build times, flags, logs,
and executable hashes are recorded in `build.json`. If other runtime changes
are introduced later, choose/review the baseline deliberately. This script is
a POSIX C build helper; it is not a Windows dependency installer.

## Run

```sh
benchmarks/run.sh \
  --c-before interpreter/build/performance-pair/before/mozhi \
  --c-after interpreter/build/performance-pair/after/mozhi \
  --vm-before interpreter/build/performance-pair/before/mozhi-fast \
  --vm-after interpreter/build/performance-pair/after/mozhi-fast \
  --output benchmarks/results/my-machine
```

Default sizes: **1M, 10M, 50M, 100M**. Default timing: two warmups, five measured
samples per engine/case, median reported, 60-second timeout **per invocation**.
The complete matrix can take hours. Choose a **fresh** output prefix; historical
reports cannot be overwritten. Every completed case updates both JSON and
Markdown reports, so partial runs retain evidence.

A small correctness and startup smoke run:

```sh
benchmarks/run.sh --c-after interpreter/build/mozhi \
  --vm-after mozhi-fast/target/release/mozhi-fast \
  --sizes 1000 --warmups 1 --repetitions 3 --timeout 30 \
  --output benchmarks/results/smoke-local
```

Use `--rustc /path/to/rustc` if Rust is not on PATH. C and VM binaries are optional
individually, but at least one Mozhi engine is required. Rust and Python are
mandatory independent references. `--workloads loops arithmetic` selects cases.
`--timeout` is a resource limit, not a target runtime. Timeouts remain explicit
and do not become estimated durations or zeroes. If the Rust reference times
out, other engines in that case are marked not-run. If Python times out, engines
can still be checked against Rust, but cross-language ratios are withheld.
Command errors and mismatches make the overall runner exit nonzero.

## Workloads

`python/workloads.py`, `rust/workloads.rs`, and `mozhi/workloads.mz.in` implement
the same algorithms with the same bounds/constants. No benchmark is a native
Mozhi build disguised as an interpreter or VM sample.

| Case | Work per input N |
| --- | --- |
| startup | Common workload program, zero work; includes parsing/dispatch setup, not an empty executable |
| loops | N counter increments; Rust is allowed to simplify/eliminate the loop |
| arithmetic | N multiply/add/modulo recurrence steps |
| calls | N calls to a modular-add function; native inlining is allowed |
| recursion | N calls, each recursively descending eight levels with a varying seed |
| arrays | N indexed read/update/checksum operations on a 256-element array |
| objects | N string-key map read/update/checksum operations |
| strings | N ASCII appends, resetting every 64 bytes |
| fibonacci | N iterative Fibonacci steps modulo 1,000,000,007 |
| primes | Trial-division count of primes up to and including N (not N outer repetitions) |
| allocation | N three-element array constructions and checksum reductions |
| fileio | N truncating writes of ten bytes, followed by reads and length checks |

All arithmetic inputs remain in safe exact ranges for the compared engines.
Overflow/negative remainder/diagnostic behavior belongs in separate regression
tests rather than benchmark-specific unchecked arithmetic. Rust may optimize
away calls, loops or allocations; that is a real native optimization and is
not artificially prevented. Consequently the allocation workload does not
measure an identical number of actual heap allocations in every language.
For ASCII inputs all engines agree on string length semantics.

## Measurement contract

- Each sample uses a fresh child process, an isolated temporary working directory,
  exact stdout comparison, and `perf_counter_ns` wall time. Every warmup **and**
  timed result is verified. Process startup, loading and printing are included.
- Rust compilation and VM bytecode generation are recorded separately. VM timings
  load the same serialized bytecode with both binaries, testing old-format
  compatibility. C timings include lexing/parsing/evaluation; they are not pure
  loop throughput or a startup-subtracted estimate.
- After independent reference agreement, medians are computed from **all**
  requested samples, retaining min/max and individual samples. No outliers are
  silently deleted. Warmups are not included in the median.
- Engine ordering is randomized for every warmup/measurement round with a
  recorded seed. Before/after are not timed in separate all-before/all-after
  blocks. Measurements do not pin a CPU or eliminate VM-host scheduling noise.
- Speedup is before / after (>1 faster). Time / Rust and time / Python ratios
  are relative wall times (>1 slower). A regression is reported, not hidden.
- File data lives only in a temporary directory. File I/O is cache-warm buffered
  filesystem work, not a durable-write/fsync or cold-storage benchmark.
- Reports record versions, executable/source/workload hashes, platform, sizes,
  repeats, warmups, compile times and timeouts. Results belong to the measured
  working tree, not necessarily to a pristine Git commit.

## Tests and architecture

```sh
python3 tests/benchmark_runner_test.py
MOZHI_VM_BEFORE=/absolute/path/to/before/mozhi-fast \
  python3 tests/runtime_perf_test.py
```

See [runtime architecture and decisions](../docs/RUNTIME_PERFORMANCE.md),
[optimization log](OPTIMIZATIONS.md), and [test results](results/TEST_RESULTS.md).
The new CI workflow checks VM portability on Linux x64/ARM64, Windows and macOS,
and C integration/sanitizers on Linux x64/ARM64. Defining that matrix is **not**
evidence of those jobs passing; actual local test coverage is documented.

## Reading the recorded experiments

- `baseline-smoke`: 1,000-unit, all-workload correctness/startup sanity check.
- `vm-step1`: rejected all-frames slot-vector candidate (recursion regression).
- `vm-step2`: adaptive loop-frame candidate.
- `c-step1`: scalar-constructor increment with five samples/two warmups.
- `full-matrix`: all requested sizes/workloads attempted with a short, explicitly
  recorded sandbox timeout. Incomplete rows are not successful measurements.

Early experiments used a semantically equivalent template with `let` declarations
inside loops. The final template uses assignment temporaries to avoid a known
pre-existing VM compiler stack-growth issue. Each report records its template
hash. Comparisons are valid **within** a report, not as cross-experiment speedup
claims between different templates. See the final report for completed cases,
measured speedups and remaining validation work.

## Native C-emitter LCG benchmark

The separate [native LCG harness](native_lcg.py) compares the captured
pre-change native emitter, current emitter, optimized C and optimized Rust
for the requested 500,000,000-step recurrence. It validates every output,
keeps compilation separate and saves medians, raw samples, flags, generated
C, binary sizes/hashes and CPU metadata.

```sh
python3 benchmarks/native_lcg.py --iterations 500000000 --warmups 1 \
  --repetitions 5 --output benchmarks/results/native-lcg-new-run
```

The checked baseline source is a pre-change capture, not a new public CLI.
See the [measured report](../docs/NATIVE_OPTIMIZATION_REPORT.md) and
[optimization scope](../docs/NATIVE_INTEGER_OPTIMIZATION.md). This completed
native benchmark does not complete the earlier mixed-runtime workload matrix.

## Native 3.11 source-stdin smoke benchmark

After building the native `target/release/mz`:

```sh
python3 -B benchmarks/native311_stdin.py --warmups 3 --samples 15 \
  --output target/native311-stdin-benchmark.json
```

This verifies output and measures startup + source ingestion + compilation/JIT +
output for a small file, small stdin script and 1 MiB whitespace-padded source.
It is not JSON throughput, filesystem API throughput or shell creation timing.
Those native APIs are not implemented yet. See the
[scripting phase report](../docs/NATIVE_311_SCRIPTING_REPORT.md) for measured scope,
results and outstanding implementation phases. No package publication occurs.

## Native Boolean-condition fast path (3.11.0)

The native emitters now copy verified Bool truthiness directly instead of
calling the general runtime helper. Numeric/String conversion and all block
fuel checks are unchanged. On one x64 sandbox, paired warm loops measured
1.10x–1.38x throughput gains; this is **not** nanosecond startup or universal
Rust-performance parity. See the
[implementation, ns/iteration results and validation](../docs/NATIVE_311_BOOL_SPEED_REPORT.md).

`benchmarks/native311_bool.py` compares separately built before/after retained
Engine workers, validates output/fuel, randomizes sample order and refuses to
overwrite evidence. Raw samples are retained under
`benchmarks/results/native311-bool-truthiness/`. ARM code-generation tests pass,
but there is no ARM hardware timing for this change.

After the C++ migration, `build_pair.py` requires a baseline containing
`object.cpp`. Use the script from the historical revision to reproduce old C
baselines; committed historical `.c` result fixtures are retained unchanged.
