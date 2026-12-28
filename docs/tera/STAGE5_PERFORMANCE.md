# Stage 5 — Performance (driver compile path vs pinned v3.20.0 baseline)

Methodology: same machine, same workloads, warm-up runs, 31 repetitions,
median measurement, output validation on every repetition (a repetition
whose output does not match the expected result is discarded and counted
as `invalid_reps` — never measured as success). Harness:
`bench/stage5_driver_bench.py` (committed; run command and raw medians in
`docs/tera/STAGE5_DRIVER_BENCH.json`). Nothing in this document is
estimated — every number comes from the harness run recorded above.

## Baseline and experimental trees

| Side | Tree | Binary | Driver sources used |
|---|---|---|---|
| Baseline | pinned `v3.20.0` tag (8175276) checkout at `/home/z/bench-builds/b3200` | rebuilt from that exact tree | that tree's `selfhost/frontend` (pre-tera stage-5 driver) |
| Experimental | `tera/3.20.0-tera-driver` (this stage) | `interpreter/build/mozhi` (3.20.0-tera) | current `selfhost/frontend` (this stage's driver) |

The pinned tree's `interpreter/include/mz_version.h` declares
`MOZHI_VERSION "3.18.0"` — the tag was cut with a stale version constant.
That is a fact of the pinned release tree; the baseline binary is the
faithful build of that tree (the tag name, not the string, defines the
baseline). No file at the pinned tag was modified to produce this report.

## Workloads

| Workload | Content | Validates |
|---|---|---|
| `driver_startup` | `mzc.mz` with no arguments (usage, exit 2) | usage line |
| `check_p01_arith` | `mzc.mz check parity/p01_arith.mz` | "checked (self-hosted scalar profile)" |
| `check_p10_multi` | `mzc.mz check parity/p10_multi.mz` (largest corpus program) | same |
| `check_parser` | `mzc.mz check parser.mz` (1513-line source through the .mz front end) | profile-gate diagnostic |
| `build_p05_logic` | `mzc.mz build parity/p05_logic.mz -o …` (compile + emit interchange) | "built" + artifact exists |

Every invocation is a fresh process; the delta therefore includes the
driver's import-closure load cost (which is where this stage's changes
live: `binfmt.mz`, `mirbin.mz`, `mir_interp.mz` are new to the closure).

## Results (31 reps / 3 warmup / median)

| Workload | Baseline | Experimental | Delta |
|---|---|---|---|
| driver_startup | 19.1 ms | 50.6 ms | **+165.0%** |
| check_p01_arith | 29.3 ms | 63.4 ms | **+116.0%** |
| check_p10_multi | 46.4 ms | 85.8 ms | **+85.1%** |
| check_parser | 1287.4 ms | 1656.7 ms | **+28.7%** |
| build_p05_logic | 51.6 ms | 91.4 ms | **+77.3%** |

## Honest interpretation

1. **The experimental driver is slower per invocation, and this is a
   regression this stage accepts deliberately.** The cause is
   structural: the driver's import closure grew by ~1,900 lines of .mz
   (`binfmt.mz` 582, `mirbin.mz` 796, plus `mir_interp.mz` reaching the
   driver for the first time), and every CLI invocation is a fresh
   process that lexes, parses and initializes that closure — including
   the CRC-32 table build — before any compilation starts. The relative
   overhead shrinks with workload size (+165% on a no-op startup,
   +28.7% on the heaviest workload), which is consistent with a fixed
   load cost under a variable compile cost.
2. **What the overhead buys** (the compile-path cost is unchanged in
   kind): byte-exact MZX 2.0 container emission (verified byte-identical
   with the production Rust writer), container verification and
   inspection, binary round trips, and the native executable path —
   none of which existed in the baseline driver.
3. **Optimization paths, all available without breaking the profile:**
   - the interpreter's module cache could persist across invocations
     (the substrate already re-opens the same files every run);
   - `mir_interp.mz` is only needed by `run`/equivalence checks — moving
     it out of the eager closure (lazy import) would remove most of the
     startup delta;
   - the CRC-32 table could be built lazily on first container encode
     instead of at module load.
   These are recorded as follow-ups, not claimed as done.
4. **Substrate runtimes are unaffected**: the compiler/optimizer/backend
   suites' timings on this branch match the pre-tera state within noise
   (the phase-level ledger `docs/tera/BENCHMARKS_TERA.md` covers the
   interpreter-facing workloads; this report covers the new driver path).
