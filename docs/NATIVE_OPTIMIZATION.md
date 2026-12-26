# Native backend optimization — the 3.20 evolution

This document records the 3.20 compiler evolution: what was added to the
Mozhi-written backend (`native/`), why each transformation is exactly
semantics-preserving, how the work is verified, and what the measured
results are. It complements `benchmarks/OPTIMIZATIONS.md` (runtime/VM
work) and `benchmarks/results/native-evolution-*` (the raw verified
numbers).

## Architecture recap

Three engines cooperate, and 3.20 touches each boundary deliberately:

```
.mz source ──C++ interpreter──────────────▶ executed (reference semantics)
.mz source ──selfhost/frontend (Pure Mozhi)▶ MIR interchange v1/v2 (JSON)
MIR JSON ───native/*.mz (Pure Mozhi)───────▶ GNU asm (arm64/x86_64/riscv64)
             verify → optimize → select → peephole → regalloc → emit
```

The optimizer, register allocator and instruction selectors are written in
Mozhi itself and run inside the C++ interpreter; the Rust bytecode VM
(`mozhi-fast/`) consumes MZX files and is unchanged by 3.20 (see the audit
section below for why).

## Level semantics (unchanged public meaning)

| Level | Passes |
| --- | --- |
| O0 | none (bit-identical input) |
| O1 | constant fold → strength reduce → copy propagation → CSE → DCE → dead-store elimination |
| O2 | O1 + global constant propagation (must-analysis) + CFG simplification |
| O3 | O2 iterated to a bounded fixpoint (8) + LICM + constant-shape unrolling |

After every chain the MIR verifier runs; a failing result rolls the whole
iteration back to the last verified module (fail-closed: nothing is ever
emitted from an invalid state). The dispatcher also reports per-pass
counters (`folds`, `strength`, `copies`, `cse`, `stores`, `global`,
`rewrote`, `hoisted`, `unrolled`, `dead`, `cfg`, `iters`, `rollback`) in
the build summary and JSON artifact.

## Pass inventory (all Pure Mozhi, `native/opt_*.mz`)

- **opt_copy_prop** (`ocp_`) — copy facts through blocks and
  single-predecessor chains; killed by any redefinition of either slot.
  Uses are rewritten, never the copies themselves.
- **opt_cse** (`ocs_`) — commutativity-normalized expression table with
  per-slot version counters. Equal operands with unchanged versions imply
  equal results; divisions stay eligible because an unchanged divisor
  cannot introduce a trap the first execution did not have.
- **opt_dse** (`ods_`) — dead stores removed under two provably safe
  cases: overwritten-before-read inside a block, and not live-out (real
  backward slot liveness) with no terminator read. The loop-body store
  that the next iteration reads through the back edge is live-out and is
  never removed.
- **opt_gcp** (`ogp_`) — global constant propagation as a must-analysis:
  a slot is constant-known only when every path agrees. Facts track a
  holder slot (exact slot rewriting without new instructions) plus a
  value (exact folds of the `ocf_fold` subset; never div/rem). Constant
  branches become jumps. Transfer and rewrite share one rule function so
  the dataflow converges on the post-rewrite state.
- **opt_licm** (`oli_`) — hoists pure non-trapping header computations
  into the preheader; the single body block of a two-block loop is also
  eligible when the header never reads the destination. div/rem never
  move (an x86-64 `idivq` trap must not move).
- **opt_unroll** (`oun_`) — counted-while loops (`lt(iv, N-const)` with a
  single `iv += 1` in one linear body) become a main loop
  (`while iv < N-3`, body ×4) plus a remainder loop (`while iv < N`). The
  body runs exactly `max(N - iv0, 0)` times for every entry value, `iv`
  ends at N, and side-effect order is preserved. The rewritten bound
  lives in a fresh slot so the remainder loop keeps the original N.

## Register allocation

- Live intervals are instruction-granular: inside a block, from the first
  def/use record to one past the last; live-in opens at the block
  boundary; live-out runs to it; live-through vregs keep the whole block.
  Single interval per vreg, so every use still lies inside its range.
- Spill selection is use-count weighted (fewest uses first, furthest end
  as tie-break). The previous furthest-end-only rule spilled loop
  accumulators whenever a tighter-interval temp conflicted with them.
- The free list is LIFO (most recently freed register reused first).

## Verification (tests/native_evolution_test.py, 33 checks)

1. 25 seeded random programs × O0–O3, byte-identical to the interpreter.
2. Integer boundaries: 2^31, 2^32, 2^53−1, 2^53+1, negatives, LCG at the
   f64-exact edge.
3. Nested loops and recursion.
4. Fail-closed refusal: malformed MIR and inexact integer constants
   (NAT005) produce a diagnostic and **no artifact**.
5. Build determinism: two O3 builds are byte-identical.
6. ARM64 constant-expansion lane checks (text-level; no cross assembler
   in the development environment).

The suite found and fixed two real codegen bugs during development: the
unroller's shared bound slot (the remainder loop compared against N−3)
and the ARM64 `movz`/`movk` expansion dropping every lane below the
highest nonzero one.

## Runtime-semantics constraints the passes live under

Discovered while writing the passes and worth knowing for future work:

- Nested reads copy: a map read out of an array is a snapshot — property
  writes on it vanish. Every pass therefore rebuilds changed
  instructions and blocks instead of mutating in place.
- Map keys are strings: slot ids are keyed via `string(slot)`.
- At most seven `import X from "path"` per module; the eighth makes the
  parser misreport an earlier import as missing. This is why
  `native/opt_evolution.mz` bundles five passes behind one import and why
  `opt_licm`/`opt_unroll` inline their CFG helpers instead of importing
  `opt_loop`.
- Imports resolve against the process CWD, not the importing file, so
  cross-context modules stay self-contained (or rely on the documented
  shims: `mir_model`/`util` exist in both `native/` and
  `selfhost/frontend/`).
- The C++ runtime's number→string/number→int conversions were 32-bit
  truncating; they now go through a clamped int64 helper. This was
  visible as wrong constants in emitted MIR/assembly before the fix.

## MZX VM audit (source-level, unchanged in 3.20)

`mozhi-fast/src/{vm,value,opcode}.rs` was audited but not modified — no
Rust toolchain was available in the development environment, so any
change would have been unverifiable, and unverifiable performance claims
are not made. Findings for future work:

1. `Op::Lt/Gt/Le/Ge` compare through `as_float()` — int64 comparisons
   lose precision above 2^53 and are slower than i64 compares. A fast
   path for `Value::Int` pairs is mechanical and low-risk.
2. `Op::Div` is f64 division while the C++ interpreter truncates integer
   division. This is a **cross-engine semantic divergence** (recorded,
   not patched by 3.20 — changing VM observable behavior needs a language
   decision, not an optimizer patch). The native backend matches the
   interpreter.
3. `Op::Const` clones the pooled value on every push; boxed string/map
   constants allocate per push. `Rc`-sharing the pool would remove that.
4. The adaptive-frames work from the previous increments (indexed locals
   for loop-bearing chunks) is intact and remains the main reason the VM
   is competitive; the remaining gap to the native backend on loop
   workloads is dispatch overhead, which is best addressed by the native
   path (this work) rather than further VM micro-tuning.
5. `mozhi-fast` cannot run the `native/` modules (stack overflow in
   module loading; `.len()` on arrays returning null under the VM) — the
   C++ interpreter is the supported host for the Mozhi-written backend,
   as the differential harness also assumes.

## Results (x86_64, verified medians; see
benchmarks/results/native-evolution-{baseline,final})

| Workload | N | baseline O3 | final O3 | speedup | spills | vs C -O2 |
| --- | ---: | ---: | ---: | ---: | --- | ---: |
| arithmetic | 10M | 76.5 ms | 28.4 ms | 2.69x | 19→13 | 3.1x |
| arithmetic | 100M | 769.7 ms | 280.6 ms | 2.74x | 19→13 | 3.2x |
| lcg | 10M | 164.4 ms | 68.6 ms | 2.40x | 17→12 | 5.8x |
| lcg | 100M | 1644.3 ms | 685.0 ms | 2.40x | 17→12 | 6.1x |
| calls | 10M | 89.7 ms | 56.5 ms | 1.59x | 27→15 | 3.6x |
| calls | 100M | 905.3 ms | 562.6 ms | 1.61x | 27→15 | 3.8x |

Every timed run's stdout was verified against the interpreter reference
(≤10M) or the verified C anchor (50M/100M); zero mismatches across all
levels and sizes. O0 is unchanged by design; the interpreter, bytecode
VM, MZX format, install.sh and all public APIs are unchanged.

### Extended run (final-ext: recursion, arrays, allocation + profiling)

`benchmarks/native_evolution.py` grew three workloads for the release
report and one rusage profile pass per engine (peak RSS via /proc VmHWM;
CPU utilization from wait4; wall time untouched, medians still come from
the pure timed passes). `benchmarks/results/native-evolution-final-ext/`
re-runs the five workloads above on the released tree (calls 100M shows
run-to-run variance against the `final` table: 733.0 ms at O3, 1.24x vs
baseline; the 2.74x/2.41x arithmetic/LCG results reproduce) and adds:

| Workload | N=10M interp | VM | C -O2 | native O3 |
| --- | ---: | ---: | ---: | ---: |
| recursion (depth 8) | 14466.0 ms | 68408.3 ms | 131.1 ms | 667.7 ms |
| arrays (256-slot) | 2087.3 ms | 3209.2 ms | 34.4 ms | unsupported (SHM001) |
| allocation (per-iter) | 4005.8 ms | 4100.7 ms | 41.7 ms | unsupported (SHM001) |

Arrays and allocation are outside the scalar MIR profile (no heap model
in the v1 integer subset), so their native rows are recorded as
unsupported — never skipped silently. The VM recursion row at 50M
exceeded the harness's 300 s per-run timeout and is recorded as a
timeout. Profiling highlights at 10M: interpreter allocation peaks at
2.8 GB RSS versus 1.4 MB for the VM; the native backend runs loop
workloads at 98-100% CPU on a 1.0-1.1 MB footprint. The release PDF
(scripts/report/, committed at mozhi-3.20-release-report.pdf) is
generated from these JSONs by scripts/report/generate_release_report.py.

## Known limits and future work

- Remainder/division by constants uses `idivq`/`sdiv`; magic-number
  multiply division is the next big win (needs a careful signed-64
  implementation and its own differential matrix).
- The VM findings above require a Rust toolchain.
- The interpreter's int64 arithmetic falls back to f64 on overflow while
  the native backend wraps — a pre-existing semantic gap on
  overflow-boundary programs, documented rather than silently narrowed.
- LICM only hoists from blocks that provably dominate the loop's reads;
  multi-block bodies with internal control flow are conservatively
  skipped.
