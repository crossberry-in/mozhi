# Native compiler optimization: measured results (unreleased)

## Result and scope

For the requested **500,000,000-iteration LCG**, the new native emitter is
**74.07× faster** than the captured all-double emitter on this machine.
All 24 invocations (one warmup plus five measured runs for each of four
engines) produced exactly **`3673082389`**, including the final newline.
The independent affine-composition oracle also produced that value.

This proves a workload-specific improvement, **not complete native semantic
parity or universal Rust-level performance**. The optimized output matches
ordinary optimized C within measurement noise; Rust is still **7.84× faster**
for this recurrence. Nothing was published or merged for this optimization.

## Environment and methodology

- CPU: Intel(R) Xeon(R) Processor @ 2.60GHz; architecture: `x86_64`; sandbox exposes 2 logical CPUs.
- Platform: `Linux-6.1.158+-x86_64-with-glibc2.36`.
- C toolchain: `cc (Debian 12.2.0-14+deb12u1) 12.2.0`.
- Rust toolchain: `rustc 1.85.0 (4d91de4e4 2025-02-17)`.
- All C engines: `cc -std=c11 -O3 -ffp-contract=off SOURCE -lm -o BINARY`.
- Rust: `rustc --edition=2021 -C opt-level=3 SOURCE -o BINARY`.
- No `-march=native`, fast-math or host-specific tuning was used.
- One warmup/engine, five measured runs/engine; engine order randomized using
  a recorded fixed seed (731). No concurrent compilation/test load was started
  during timing. Process startup and printing are included, compilation is not.
- Each output is validated before accepting its time. No cached answers,
  hand-coded final result, extrapolation or timeout-as-zero behavior.
- Baseline is an exact pre-change copy of the native emitter in
  [`baseline_native_build.rs`](../benchmarks/native/baseline_native_build.rs).
  Its SHA-256 is `b52394384033d2cb393ee12f5435577739865456417d9f1f38c22b52b311a822`.
  Both emitters use the same parser; the timed workload uses unchanged literals.

## Timings and sizes

| Engine | Median seconds | Speedup vs before | Binary bytes | C/Rust compile seconds |
|---|---:|---:|---:|---:|
| before | 45.025956 | 1.00× | 16,104 | 0.050806 |
| after | 0.607910 | 74.07× | 16,056 | 0.039828 |
| c | 0.608669 | 73.97× | 15,968 | 0.039642 |
| rust | 0.077514 | 580.88× | 3,974,544 | 0.135284 |

Names: `before` = existing native emitter; `after` = optimized native emitter;
`c` = equivalent uint32 C loop; `rust` = equivalent wrapping-u32 Rust loop.
Binary sizes are unstripped toolchain defaults. Rust includes much of its
standard runtime in the executable; C links system libraries dynamically.
These sizes are not a comparison of total installed memory/footprint.
Emitter compilation times are recorded separately in JSON.

### Raw measured samples

- **before:** 44.926493, 45.025956, 45.923856, 45.265087, 44.903780 seconds.
- **after:** 0.607968, 0.605892, 0.607910, 0.606287, 0.611778 seconds.
- **c:** 0.607552, 0.605731, 0.608728, 0.612951, 0.608669 seconds.
- **rust:** 0.077719, 0.077487, 0.077514, 0.077363, 0.077677 seconds.

## Generated C comparison

### Before (actual emitted source)

```c
#include <stdio.h>
#include <math.h>
static double mz_identity(double x) { return x; }
int main(void) {
double mzv_n = 500000000.0;
double mzv_x = 123456789.0;
double mzv_i = 0.0;
while (((mzv_i) < (mzv_n))) {
(mzv_x = fmod(((((mzv_x) * (1664525.0))) + (1013904223.0)), 4294967296.0));
(mzv_i = ((mzv_i) + (1.0)));

}
printf("%.15g", (double)(mzv_x));
putchar('\n');
return 0;
}
```

### After (actual emitted source)

```c
/* Mozhi: proved int64-domain integer specialization. */
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
int main(void) {
uint32_t mzv_x = (uint32_t)UINT64_C(123456789);
uint32_t mzv_i = (uint32_t)UINT64_C(0);
{
while (((uint64_t)mzv_i < UINT64_C(500000000))) {
mzv_x = (uint32_t)((((uint64_t)mzv_x * UINT64_C(1664525)) + UINT64_C(1013904223)));
mzv_i = (uint32_t)((uint64_t)mzv_i + UINT64_C(1));
}
}
printf("%" PRIu64, (uint64_t)mzv_x);
putchar('\n');
return 0;
}
```

The after loop retains wide integer intermediates deliberately. Its final
`uint32_t` truncation is proven equivalent to nonnegative modulo 2^32; GCC
lowers the loop to `imull`, `addl`, a counter decrement and a branch. There
is no `fmod` call, integer-to-double conversion or allocation inside it.
The invariant bound `n` disappeared through constant propagation.

Rust/LLVM's emitted assembly collapses eight affine recurrence updates into
one multiply/add and decrements its loop counter by eight. GCC's regular C
loop performs one update per iteration. That observed compiler transformation
explains much of Rust's remaining advantage; it is not a cached answer and
no equivalent Mozhi-specific affine-loop collapsing pass is claimed here.

## Correctness and regressions

Passed locally with GCC:

- 13 embedded/compiler Rust tests, including unsigned-rewrite refusal,
  invalid profiles, oversized literals and C ABI error-buffer handling.
- 12 Rust binary/VM unit tests.
- 9 native integer Python tests: 30 source cases compared with interpreter
  output across `-O0`, `-O3` and fatal generated-C UBSan (90 C binaries/runs).
  Cases include exact >2^53 integers, signed boundaries, division/remainder,
  negative modulo, uint32/uint64 storage, nested loops, conditionals,
  constant/dead-code behavior and 20 seeded randomized modular loops.
- Unproved overflow, float, function, zero-divisor and noncanonical-loop
  cases checked for unchanged fallback C, not mislabeled as semantic fixes.
- All four profiles and `CC` selection; host flags absent outside explicit
  performance mode; a simulated cross target rejected without overwriting
  the previous executable. TOML and legacy CLI settings tested.
- 6 unified CLI tests and 15 native/configuration/package lifecycle tests.
- 23 package resolver, 4 npm assembly, 22 Node package-manager and 5 benchmark
  runner tests; all 9 existing runtime regression tests and all 10 `.test.mz`
  unit files.
- `native-cli` and `fsdemo` examples built and ran with all four profiles.
- Native-integer (9) and unified-CLI (6) tests also passed against a C
  ASan/fatal-UBSan build. Leak detection was disabled per existing policy;
  Rust itself was not sanitizer-instrumented. No leak-free claim is made.
- Existing shell suites: HTTP server 29, hardening 13, language 30,
  diagnostics 32, AI 21, alias 12, packages 78, apps 22 and hashes 13 passed.

The full `make test` is **not green**: its HTTP client suite still reports
12 passed / 1 failed at the previously observed live HTTPS/TLS check
(`true/200` expected, `false/0` returned). This is not relabeled as success.
Clang was not installed in this sandbox, and ARM64/macOS/Windows execution
was not tested. New CI defines GCC/Clang Linux x64/ARM64 coverage but has not
been dispatched; a workflow definition is not a completed portability test.

## Remaining limitations

See [design, proof rules and profiles](NATIVE_INTEGER_OPTIMIZATION.md).
This pass specializes proved integer programs and conservatively declines
functions, floats, C-style for-loops, shadowing and unproved control flow.
It does not introduce unsigned source-level wraparound or change signed
int64 overflow into unsigned wraparound. The generic all-double path still
has pre-existing interpreter differences (including integer division,
floating output/modulo and zero-divisor behavior). Use interpreter mode when
those semantics are needed. Full-language exact native semantics remain work.

## Reproduce

```sh
make -C interpreter test-native-integers
python3 benchmarks/native_lcg.py --iterations 500000000 --warmups 1 \
  --repetitions 5 --output benchmarks/results/native-lcg-another-run
```

Use `--rustc /path/to/rustc` if necessary. A fresh output directory is required.
The complete JSON report, source hashes, incremental samples, generated C,
Mozhi workload and C/Rust reference sources are in
[`benchmarks/results/native-lcg-500m/`](../benchmarks/results/native-lcg-500m/).
Generated executables/toolchains are kept out of Git.
