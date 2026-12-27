# Interpreter Performance Round — 3.20.0

Status: implemented on `perf/3.20-optimizations` (2026-12-27).
Scope: C++ interpreter runtime only — no language, CLI, package-format or
API changes. Everything measurable in this document was produced by
`bench/perf_suite.py` (committed with this round), which verifies every
workload's output BEFORE accepting any timing.

## 1. Method

Three builds from the same machine, same Makefile flags (`-O3`), same
source files:

| build | source |
|---|---|
| 3.18.0 | commit `fec6666` ("3.18.0 release docs") |
| 3.20.0 original | tag `v3.20.0` (commit `9858813`) |
| 3.20.0 optimized | `perf/3.20-optimizations` branch head |

- Workloads: startup, int arithmetic (1M iters), 100,000-iteration loop,
  1M-iteration loop, function calls (200k), string concat (20k), JSON
  round trip (2k), filesystem appends (2k), `mz pkg build`, `mz pkg
  verify`, `mz test` fixture run.
- 3 warm-up runs, 31 measured iterations per workload per build.
- Per-run peak RSS from `os.wait4` rusage (`ru_maxrss`).
- Median, mean, min, max and standard deviation are recorded in
  `benchmarks/results/perf-3.20.0-optimization/perf_results.json`.

Machine: Linux 5.10.134 x86_64, 2 vCPU shared sandbox (absolute numbers
differ from other machines; the three-way comparison is same-machine).

## 2. Was there a 3.18.0 → 3.20.0 regression?

No. Same-machine medians:

| workload | 3.18.0 | 3.20.0 | delta |
|---|---|---|---|
| startup | 3.320 ms | 3.279 ms | −1.2% (noise) |
| int_arith | 47.254 ms | 46.863 ms | −0.8% (noise) |

The interpreter source diff between the two releases touches exactly two
files (`object.cpp`: 64-bit conversion correctness in slow-path builtins;
`mz_watch.cpp`: mtime portability), none of which are on the per-iteration
or startup paths. Preliminary external measurements that suggested +6%
startup / +8.8% arithmetic did not reproduce on identical hardware and
should be treated as environment noise, exactly as their original report
caveated.

## 3. What was changed (commits, in order)

1. **`d06891a` — perf(startup): lazy-load libssl/libcrypto through the
   mz_tls shim.** Profiling (`--version` at 2.33 ms vs a `MOZHI_NO_TLS`
   build at 1.10 ms, main() itself 0.03 ms) showed the dynamic loader +
   OpenSSL DSO initializers cost ~1.2 ms on every invocation. New
   `interpreter/include/mz_tls.h` + `src/mz_tls.cpp` dlopen
   `libssl.so.3`/`libcrypto.so.3` (`.so` fallback) on the first HTTPS
   request and forward all 16 used entry points through resolved function
   pointers. Call sites (`modules/mz_http.cpp`, `mz_diag_ai.cpp`) use the
   shim; the Makefile stops linking `-lssl -lcrypto`. Runtime behavior:
   identical when the libraries exist (verified live), documented no-TLS
   error when they do not.
2. **`e4e85ee` — fix(version): stamp the interpreter as 3.20.0.**
   `mz_version.h` still said 3.18.0 (the mismatch flagged by the v3.20.0
   release audit), so every 3.19.x/3.20.0 binary reported `Mozhi 3.18.0`.
3. **`c5a13e6` — perf(eval): single-allocation string concatenation.**
   `eval_infix '+'` on two strings: malloc + snprintf + strdup + free →
   one malloc + two exact memcpy segments. Payload contract unchanged
   (plain NUL-terminated malloc'd buffer owned by the Object).
4. **`3b1c6c0` — perf(eval): faster call path.** Call arguments evaluate
   through `eval_operand_fast` (literal/identifier shapes skip the
   generic dispatcher with an identical fallback), and returning a string
   hands over the immutable shell instead of strdup-cloning it (the same
   rule `object_clone` already applies to int/float).
5. **`0d19551` — bench(perf): the suite + released results.**
6. **`ca1f9a0` — docs(changelog): this round.**

## 4. Results (medians of 31 verified runs)

| workload | 3.18.0 | 3.20.0 orig | 3.20.0 opt | opt vs orig | opt vs 3.18 |
|---|---|---|---|---|---|
| startup | 3.320 | 3.279 | **2.151** | **−34.4%** | −35.2% |
| strings | 13.430 | 13.461 | **6.874** | **−48.9%** | −48.8% |
| pkg_build | 3.622 | 3.582 | **2.445** | −31.7% | −32.5% |
| pkg_verify | 3.423 | 3.388 | **2.281** | −32.7% | −33.4% |
| test_exec | 4.101 | 4.072 | **2.961** | −27.3% | −27.8% |
| jsonops | 8.231 | 8.195 | 7.096 | −13.4% | −13.8% |
| fileio | 13.518 | 13.374 | 12.257 | −8.4% | −9.3% |
| loop100k | 7.790 | 7.819 | 6.637 | −15.1% | −14.8% |
| funcalls | 34.576 | 35.104 | 34.221 | −2.5% | −1.0% |
| loop1m | 46.324 | 46.292 | 45.479 | −1.8% | −1.8% |
| int_arith | 47.254 | 46.863 | 46.339 | −1.1% | −1.9% |

(ms; jsonops/fileio/loop100k/pkg/test totals include the process startup,
which alone explains most of their delta. Excluding startup, string
concat is −53.6% and the remaining loop/call compute is −1 to −2%.)

Peak RSS (median, KiB): unchanged everywhere except funcalls
20012 → 17696 (−11.6%); all other workloads ±0.3%.

## 5. Correctness

Every optimization was verified after its commit:

- 9 language test files (math, json, map, hash, closure, shortcircuit,
  shadow, retref, fs_sandbox), integration, hardening, lang_features,
  diagnostics, error_engine (78), ai (21), app (22), mz_alias.
- TLS-critical: `http_client_test.sh` live HTTPS with certificate
  verification; `pkg_fast_test.sh` (58) incl. checksum/identity checks.
- Package/ABI: `pkg_test.sh`, `pkg_native_test.sh` (80),
  `mzx_module_test.sh` (80 — MZX ABI), `import_mzx_test.sh` (3),
  `pkg_resolve_test.py`.
- Native backend: `native_integer_test.py` (9), `native_mz_backend_test.py`
  (43 differential checks, zero mismatches), `native_build_test.py`,
  `live_dev_test.py`, `asm_ops_test.py` parity.
- `speed_regression_test.py` (25 guards) — all pass.

## 6. Remaining bottlenecks and recommended next steps

1. **Tree-walking iteration floor.** int_arith runs at ~46 ns/iteration.
   The safe fast paths (borrowed-reference loop guards, fused int
   assignments, pooled shells, interned names) already exist. Meaningful
   further gains (5-10x) require a bytecode VM with a register-based
   closure frame — the `mozhi-fast` crate is a starting point but is NOT
   wired into the CLI, and swapping engines is out of scope for a
   compatibility-preserving round.
2. **Quadratic string growth.** `s = s + x` in a loop remains O(n²)
   (strlen + full copy per concat). A builder API (e.g. `strbuf`) or
   rope strings would fix it without changing `+` semantics; needs a
   small language addition (out of scope here).
3. **Environment lookup.** Scope chains are linked lists; hot functions
   with many locals could use per-frame open-addressing tables. Measured
   impact on current benchmarks is small (2-3 entry chains), so it was
   deliberately not attempted in this round.
4. **Return-wrapper churn.** Each `return` allocates/frees an OBJ_RETURN
   wrapper shell (pooled). Encoding returns differently would touch the
   eval_block contract everywhere — high risk, low reward.
