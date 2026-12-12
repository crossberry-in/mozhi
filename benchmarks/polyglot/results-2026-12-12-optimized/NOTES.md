# Polyglot loop benchmark — 2026-12-12 interpreter optimization round

Run on the Mozhi development container (Linux x86_64, shared sandbox CPU),
`python3 run_bench.py --runs 10 --warmups 2`, all checksums verified
(500000500000). `rustc` was not available in that environment, so this
CSV/chart covers Mozhi, Python and C; the CI workflow
(`runtime-performance.yml`) runs the same runner with rustc present and
adds the Rust column on `ubuntu-24.04` and `ubuntu-24.04-arm`.

## What changed in the interpreter this round (all measured with the same
10-run protocol on the same machine, `while` loop 1..1,000,000)

| Stage | loop 1M mean | loop 10M mean |
| --- | --- | --- |
| baseline (v3.12 tree, -O2) | 104.02 ms | 984.7 ms |
| + interned identifier literals + pointer-compare scope lookups | 100.50 ms | — |
| + Makefile default -O3 | 86.39 ms | — |
| + guarded fast paths (fused int assignment, inline operands, int64 loop guards) | 56.20 ms | 546.7 ms |
| + fast_ops.S assembly comparisons wired (x86_64) | 55.98 ms | 543.0 ms |

Python on the same machine: ~154-156 ms for the 1M loop; the compiled C
reference: ~0.35-0.43 ms. Net effect: the interpreted `mz run` loop is
~1.85x faster than before and ~2.5-2.7x faster than CPython on identical
hardware, while C remains far ahead — an interpreter cannot reach
compiled-code speed without AOT compilation, which Mozhi provides
separately through `mz build --mode native` (Rust emitter, needs a
`MOZHI_NATIVE=1` build).

## Fast-path safety contract

Every accelerator falls back to the generic evaluator on any deviation
(undefined name, non-int operand, division by zero, int64 overflow
promotion), so diagnostics and semantics are unchanged; the generic path
re-evaluates the same pure expression. The full suite passed after the
change: 9 .mz unit tests, integration 29/29, hardening 13/13,
lang_features 30/30, diagnostics 32/32, mz_alias 12/12, pkg 78/78,
app 22/22, py_frontend 44/44, import_mzx 3/3, asm parity (asm + fallback
modes). The only failing checks in that environment were pre-existing and
environmental: unified_build tests require the rustc-embedded native
build, and one live-HTTPS endpoint returned 404 from the sandbox.

## Assembly backend note

`interpreter/native/fast_ops.S` (x86_64 + AArch64 Linux) now implements
the comparison primitives actually called by the evaluator
(fast_int_lt/le/gt/ge/eq/ne) plus wrap-only arithmetic, div/mod with a
0-on-degenerate-input contract, and fast_pow/string_eq. `fast_int_*`
comparisons are wired into `loop_guard_eval` and the generic infix int
path. Measured effect on this workload: within run-to-run noise (55.98 vs
56.20 ms) — the compiler already emits single-instruction comparisons, so
the assembly backend is kept for ABI/toolchain portability, as a
documented extension point, and because it is now a tested, parity-proven
component rather than dead code. The broken `fast_strlen` from the
original file was removed. Build with `MZ_NO_ASM_OPS=1` to force the C
fallbacks; `tests/asm_ops_test.py` asserts backend parity in both modes.
