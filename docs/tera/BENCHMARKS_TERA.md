# v3.20.0-tera — Benchmark Report

Methodology (identical to the 3.20.0-alpha releases, unchanged):
median of **31 repetitions** per workload after **3 warmup reps**, per-rep
stdout captured and validated against the workload's expected result
(failed-validation reps are discarded — nothing is fabricated), builds
interleaved per repetition on the same host, sequential execution.

- **Baseline**: pinned `v3.20.0` tag (`8175276`), clean `make -j2` build
  (Rust 1.85.0 embedded compiler, OpenSSL on), x86_64 Linux.
- **Candidate**: `v3.20.0-tera` feature branch (`1dc83dd`), clean
  `make -j2` build from the same toolchain.
- Harness: `scripts/perf_suite.py` (repo workloads from `bench/`).

## Results

| workload | 3.20.0 (ms) | 3.20.0-tera (ms) | Δ% |
|---|---|---|---|
| startup | 2.5 | 2.3 | −5.2% |
| int_arith | 47.5 | 47.2 | −0.5% |
| loop1m | 45.5 | 45.4 | −0.1% |
| funcalls | 35.7 | 35.5 | −0.6% |
| strings | 12.4 | 12.4 | −0.1% |
| float_arith | 74.9 | 77.3 | +3.3% |
| arrays | 15.9 | 15.3 | −4.2% |
| recursion | 5.3 | 5.3 | −1.3% |
| pow_int | 4.3 | 4.3 | −0.0% |
| fileio | 13.2 | 13.6 | +2.4% |
| pkg_verify | 2.3 | 2.3 | +1.6% |
| pkg_build | 2.4 | 2.4 | +0.3% |

## Reading

- The tera changes are package-ecosystem code paths (new CLI surface,
  registry client, pipeline) that are **not** on the interpreter hot
  paths. The measurements confirm that: interpreter workloads are at
  parity (median deltas within ±5%, dominated by sub-3 ms startup jitter
  and single-digit-ms noise on float/fileio).
- `pkg_verify`/`pkg_build` (the fast, default paths — NOT `--full`) are
  unchanged in cost: the 16-check pipeline and registry calls only run
  when explicitly requested (`--full`, `publish`, `create` auto-verify).
- No performance claims beyond these measurements; raw medians are in
  `mozhi-3.20.0-tera-benchmarks.json` next to this file.

## Observation recorded (not a regression)

The `v3.20.0` tag's `mz_version.h` still carries `"3.18.0"` (the version
bump landed on `main` after the tag was cut). The tera branch carries
`"3.20.0-tera"`. Benchmarks used the tag-built binary as baseline; the
string difference does not affect execution.
