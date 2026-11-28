# Native integer specialization (unreleased)

This source-tree change is **not** in the published npm 3.10.0 artifact. The
public interface remains `mozhi build` / `mz build`; there is no new language,
separate compiler installation, or special benchmark syntax.

## Implementation

`mozhi-fast/src/native_build.rs` retains the general native emitter. It first
asks `native_build/integer.rs` for a proof-directed specialization of the
parsed program. Failure to prove the complete eligible program falls back to
the existing emitter; it never partially guesses a variable's type.

The specialized path supports integer bindings/assignments, arithmetic,
comparisons, literal printing, blocks, conditionals, and canonical increasing
`while` loops, including some nested loops. Functions, floats, C-style `for`,
shadowing and noncanonical control flow stay on the general path. This is
conservative whole-program specialization, not a complete dynamic type system.

### Numeric proof

- Every expression has an interval within the interpreter's signed-int64
  domain. Addition, subtraction, multiplication, division, remainder and unary
  negation are checked for **intermediate**, not just final-store, overflow.
- Loops use inductive invariants: initialization must fit the proposed range;
  the true edge narrows the counter; every body update must preserve the range.
  Modulo-state bounds are not justified by the initializer alone.
- Negative remainder follows truncation-toward-zero C/int64 behavior. Zero
  divisors and the `INT64_MIN / -1` pair are never emitted as unchecked signed
  C arithmetic by this path. If a proof fails, the general emitter is used.
- Storage is `uint32_t` for proved `[0, UINT32_MAX]` locals, `uint64_t` for
  larger nonnegative locals, and `int64_t` where negatives are possible.
  Unsigned storage does **not** add unsigned source literals above INT64_MAX
  or change Mozhi's overflow-to-float rules into wraparound rules.
- Wide intermediates are kept where needed. Mixed signed/unsigned operands
  are explicitly converted into a proved common domain before C arithmetic.
- Integer output uses `<inttypes.h>` formats, not a conversion to `double`.
- Oversized integer tokens now fail closed instead of silently lexing as zero.

### Why the LCG modulo can disappear

For the requested recurrence, `x` starts at 123456789 and remains in
`[0, 4294967295]`. Before reduction, the largest possible value is
`4294967295 * 1664525 + 1013904223 = 7149081450614098`.
This is nonnegative, below INT64_MAX, and even below the exact-integer limit
of binary64. Therefore both the captured native emitter and interpreter
compute the same numerator for this workload.

Only after proving these facts does codegen replace `% 4294967296` with a
`uint32_t` truncation. Wide C intermediate expressions are intentionally
retained for portable correctness; GCC can lower the final truncating
assignment to low-32-bit multiply/add instructions. Negative numerators,
floats, possible signed overflow or an unproved loop invariant do not get
this rewrite. Other integer remainders become C `%`, never `fmod()`.

### Loop and scalar optimizations

- Canonical induction-variable bounds allow efficient integer counters.
- Singleton interval facts propagate constants and fold pure expressions.
- Proven constant conditionals omit dead branches, after analysis.
- Pure unused initializations can be removed after constant propagation.
- Proven-safe arithmetic independent of a loop's write set is hoisted into
  `const` temporaries. In nested loops an outer counter may be invariant to
  the inner loop, but never to its own loop.
- Power-of-two remainder/truncation exposes strength reduction. Further
  induction simplification, multiplication/shift selection, unrolling and
  dead-store elimination are left to GCC/Clang rather than duplicating their
  target-specific optimizers. General loop fusion/vectorization is not added.
- Analysis has a work/depth limit; pathological inputs decline specialization
  instead of unbounded optimization work.

## Build profiles and compiler selection

```sh
CC=gcc mozhi build --mode native --profile debug -o debug/tool
CC=clang mz build --mode native --profile portable -o dist/release/tool
mz build --mode native --profile performance -o dist/local/tool
```

| Profile | Flags after `-std=c11` |
|---|---|
| `debug` | `-O0 -g -ffp-contract=off` |
| `release` | `-O3 -ffp-contract=off` |
| `portable` | `-O3 -ffp-contract=off` |
| `performance` | `-O3 -ffp-contract=off -march=native` |

`CC` is one executable name/path, not a shell string. FP contraction is disabled
so enabling host CPU support cannot silently introduce fused floating-point
arithmetic. Performance mode is explicit, checks the compiler-reported target
against the host, and probes flag support before compiling the program. Only
supported x86_64/aarch64 host targets are currently enabled. Use portable mode
for cross-compilation; a failed performance probe preserves existing output.
Portable means no host-specific CPU flags, not a universal/static binary.

```toml
[build]
mode = "native"
profile = "portable"
output = "dist/release/tool"
```

`profile` takes precedence over the legacy `release` boolean when both appear
in TOML. CLI flags override TOML; among `--profile`, `--release` and `--debug`,
the last flag wins. `--release` / `--debug`, the Rust `build(..., bool)` API and
the original boolean C ABI remain supported. A profile-aware C ABI is additive.
Profiles affect native compilation only; there is still just one `mode` key.

## Validation and reproduction

```sh
make -C interpreter test-native-integers
cargo test --manifest-path mozhi-fast/Cargo.toml
python3 benchmarks/native_lcg.py --iterations 500000000 --warmups 1 \
  --repetitions 5 --output benchmarks/results/native-lcg-new-run
```

Choose a fresh report directory. The benchmark captures output for every
warmup and sample, uses an independent affine-composition oracle, compares
old/new native emitters against real C and Rust loops, randomizes invocation
order and excludes compilation from execution timing. The baseline emitter
fixture is an exact pre-change source capture, not a reimplementation of the
old algorithm. Generated C, flags, CPU, binary sizes/hashes, build times and
raw samples accompany the report. Timed workloads contain no hard-coded final answer.

The Python regressions compare specialized programs against the interpreter
at `-O0`, `-O3` and fatal generated-C UBSan settings, including seeded randomized
modular loops. They also check the unchanged fallback, negative modulo,
64-bit boundaries, branch behavior, nested-loop hoisting, profile selection,
cross-target rejection and previous-output preservation. Clang is exercised
when available; the CI definition covers GCC/Clang on Linux x64/ARM64. A CI
configuration is not evidence that those remote jobs have run.

## Scope and remaining semantic debt

This does **not** complete full native/interpreter parity. The generic
functions/floating-point path still has pre-existing all-double semantics,
including integer-division, float-formatting/remainder and zero-divisor
behavior that can differ from the interpreter. Representative unproved cases
are tested for byte-for-byte unchanged generated C, not falsely labeled as
fixed. Interpreter mode remains necessary when those semantics matter.

Programs whose integer overflow may require a dynamic int-to-float transition
are not specialized. The pass does not support arbitrary recursive function
inference, arbitrary loop bounds, exact unsigned-64 source semantics, or
compiled module imports. Speedup on the LCG is not evidence of those features.
See the accompanying performance report for measured results and test caveats.
