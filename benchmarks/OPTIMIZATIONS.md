# Runtime optimization log

## Increment 0 — reproducible starting point

- Inspected the shipped C AST evaluator, Rust compiler/stack VM, native numeric
  compiler, standard libraries, npm launcher and the stub top-level workspace.
- Preserved the existing dirty worktree. Built and retained separate before
  binaries before editing runtime code; fingerprints are in the reports.
- Added independent Rust/Python/Mozhi algorithms covering twelve workloads and
  requested 1M/10M/50M/100M sizes. The runner records raw verified samples,
  randomized timing order, warmups, medians, compilation costs, ratios and limits.
- Profiled the pre-optimization C arithmetic workload with gprof. Numeric
  expression dispatch and boxed-value lifetime work dominate; parser/lexer work
  is small in long loops. String operations and recursion have different costs.

## Increment 1 — indexed locals, rejected broad candidate

- Reused existing bytecode name indexes to hold local values without hashing.
- First applied slot vectors to every frame, synchronizing at capture/import/exit.
- Measured a substantial loop gain but a recursion regression (see `vm-step1`).
  Did not retain this as the final implementation.

## Increment 2 — adaptive VM frames, retained

- Classify loop-bearing chunks once when constructing the VM.
- Use indexed local slots for those frames; use the existing map path for tiny
  straight-line/recursive frames. Remove an unnecessary temporary name clone.
- Synchronize before closure snapshots/imports and on success **or error**.
  Invalidate slots after imports. Preserve lexical fallback, builtin shadowing,
  shared mutable arrays/maps and old bytecode encoding.
- Measured gains in loops, arithmetic, arrays, Fibonacci and other tested cases.
  No claim of general register-VM or Rust-native performance.
- Added direct Rust frame tests and baseline differential execution tests,
  including documented pre-existing module behavior.

## Increment 3 — C scalar allocation initialization, retained

- Split pooled shell acquisition from union zeroing.
- Numeric constructors initialize their active scalar field directly; public
  object_new and all non-scalar initialization contracts retain full zeroing.
- Small measured numeric-loop gain. No ownership, overflow, error or API changes.
  String changes are within observed noise and are not advertised as a gain.
- Checked int64 boundary behavior and fatal ASan/UBSan unit/regression tests.

## Not part of this increment

- A new parser/lexer, default-backend switch, general native/JIT/LLVM/Cranelift
  implementation, object shape inline caches, new garbage collector, or
  semantics-sensitive constant-folding/CSE/dead-code passes.
- Platform release publication, automatic PR merge, or performance guarantees.
- Fixing every pre-existing numeric/module/compiler bug in the Rust VM.

Follow-up work should keep each optimization independently measurable and
correctness-gated. Highest-value candidates: lowering the existing C AST into a
compatible execution form, stable function-chunk identities and leaner calls,
VM stack-lifetime fixes, C binding indexes for large frames, exact checked VM
integer math, and string operations that avoid repeated scans/copies. Each needs
its own before/after data and error/aliasing/overflow tests.
