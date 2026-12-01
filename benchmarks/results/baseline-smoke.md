# Mozhi runtime measurements

Measured process wall time, including startup/loading/output. Lower is better.
C timings also include lexing/parsing; VM timings load precompiled bytecode.
Compilation is separate. No startup subtraction or Rust-equivalence claims.

Platform: `Linux-6.1.158+-x86_64-with-glibc2.36`

| Workload | N | Engine | Median ms | / Rust | / Python | Status |
| --- | ---: | --- | ---: | ---: | ---: | --- |
| startup | 0 | rust | 1.4097 | 1.0000 | 0.1330 | ok |
| startup | 0 | python | 10.6032 | 7.5216 | 1.0000 | ok |
| startup | 0 | c-before | 1.5884 | 1.1268 | 0.1498 | ok |
| startup | 0 | vm-before | 1.5267 | 1.0830 | 0.1440 | ok |
| loops | 1000 | rust | 1.4096 | 1.0000 | 0.1315 | ok |
| loops | 1000 | python | 10.7204 | 7.6054 | 1.0000 | ok |
| loops | 1000 | c-before | 2.0137 | 1.4286 | 0.1878 | ok |
| loops | 1000 | vm-before | 1.9109 | 1.3557 | 0.1782 | ok |
| arithmetic | 1000 | rust | 1.5387 | 1.0000 | 0.1398 | ok |
| arithmetic | 1000 | python | 11.0084 | 7.1544 | 1.0000 | ok |
| arithmetic | 1000 | c-before | 1.9259 | 1.2516 | 0.1749 | ok |
| arithmetic | 1000 | vm-before | 2.2713 | 1.4762 | 0.2063 | ok |
| calls | 1000 | rust | 1.4257 | 1.0000 | 0.1346 | ok |
| calls | 1000 | python | 10.5908 | 7.4282 | 1.0000 | ok |
| calls | 1000 | c-before | 2.0239 | 1.4195 | 0.1911 | ok |
| calls | 1000 | vm-before | 3.0234 | 2.1206 | 0.2855 | ok |
| recursion | 1000 | rust | 1.7765 | 1.0000 | 0.1335 | ok |
| recursion | 1000 | python | 13.3109 | 7.4928 | 1.0000 | ok |
| recursion | 1000 | c-before | 4.6062 | 2.5928 | 0.3460 | ok |
| recursion | 1000 | vm-before | 15.0117 | 8.4501 | 1.1278 | ok |
| arrays | 1000 | rust | 1.3745 | 1.0000 | 0.1260 | ok |
| arrays | 1000 | python | 10.9045 | 7.9334 | 1.0000 | ok |
| arrays | 1000 | c-before | 2.1982 | 1.5993 | 0.2016 | ok |
| arrays | 1000 | vm-before | 2.7449 | 1.9970 | 0.2517 | ok |
| objects | 1000 | rust | 1.6207 | 1.0000 | 0.1496 | ok |
| objects | 1000 | python | 10.8314 | 6.6833 | 1.0000 | ok |
| objects | 1000 | c-before | 2.0489 | 1.2642 | 0.1892 | ok |
| objects | 1000 | vm-before | 2.6988 | 1.6652 | 0.2492 | ok |
| strings | 1000 | rust | 1.5562 | 1.0000 | 0.1007 | ok |
| strings | 1000 | python | 15.4557 | 9.9318 | 1.0000 | ok |
| strings | 1000 | c-before | 2.1398 | 1.3750 | 0.1384 | ok |
| strings | 1000 | vm-before | 3.7027 | 2.3793 | 0.2396 | ok |
| fibonacci | 1000 | rust | 1.5848 | 1.0000 | 0.1438 | ok |
| fibonacci | 1000 | python | 11.0232 | 6.9557 | 1.0000 | ok |
| fibonacci | 1000 | c-before | 2.0738 | 1.3085 | 0.1881 | ok |
| fibonacci | 1000 | vm-before | 2.6734 | 1.6869 | 0.2425 | ok |
| primes | 1000 | rust | 1.4377 | 1.0000 | 0.1301 | ok |
| primes | 1000 | python | 11.0498 | 7.6856 | 1.0000 | ok |
| primes | 1000 | c-before | 2.6759 | 1.8612 | 0.2422 | ok |
| primes | 1000 | vm-before | 4.6801 | 3.2552 | 0.4235 | ok |
| allocation | 1000 | rust | 1.4063 | 1.0000 | 0.1329 | ok |
| allocation | 1000 | python | 10.5830 | 7.5255 | 1.0000 | ok |
| allocation | 1000 | c-before | 2.1762 | 1.5475 | 0.2056 | ok |
| allocation | 1000 | vm-before | 2.7592 | 1.9620 | 0.2607 | ok |
| fileio | 1000 | rust | 11.4913 | 1.0000 | 0.3348 | ok |
| fileio | 1000 | python | 34.3244 | 2.9870 | 1.0000 | ok |
| fileio | 1000 | c-before | 15.2095 | 1.3236 | 0.4431 | ok |
| fileio | 1000 | vm-before | 13.0337 | 1.1342 | 0.3797 | ok |

## Before / after speedup

| Workload | N | C | VM |
| --- | ---: | ---: | ---: |
| startup | 0 | — | — |
| loops | 1000 | — | — |
| arithmetic | 1000 | — | — |
| calls | 1000 | — | — |
| recursion | 1000 | — | — |
| arrays | 1000 | — | — |
| objects | 1000 | — | — |
| strings | 1000 | — | — |
| fibonacci | 1000 | — | — |
| primes | 1000 | — | — |
| allocation | 1000 | — | — |
| fileio | 1000 | — | — |

A speedup below 1 is a regression. Missing ratios are not successes.
Timeouts/error/mismatch rows are retained; medians require all timed samples.
Ratios require agreement between the independent Rust and Python references.

## Compilation seconds

```json
{
  "rust": 0.324777733,
  "vm/startup/0": 0.002159119,
  "vm/loops/1000": 0.002016485,
  "vm/arithmetic/1000": 0.0018705,
  "vm/calls/1000": 0.001925346,
  "vm/recursion/1000": 0.001792378,
  "vm/arrays/1000": 0.002263884,
  "vm/objects/1000": 0.001840647,
  "vm/strings/1000": 0.001904776,
  "vm/fibonacci/1000": 0.002023736,
  "vm/primes/1000": 0.002064156,
  "vm/allocation/1000": 0.001956105,
  "vm/fileio/1000": 0.001927132
}
```

## Methodology / limitations

- Shared virtualized Linux host; not isolated CPU hardware. Raw samples and hashes are retained.
- Each sample is a fresh process. Page caches are warm; file I/O is not a cold-disk benchmark.
- All workloads use the same algorithms, fixed positive operands, and exact decimal stdout checks.
- N means loop iterations except primes (inclusive upper bound); startup always does zero work.
- Rust -O may inline, remove allocations, or simplify loops; no artificial anti-optimization barriers.
- Interpreter and VM are separate implementations with known compatibility gaps; do not conflate them.
- Overflow is excluded from these performance inputs and tested separately; no feature-removing fast mode.
- C parsing is included in execution; Rust and VM code compilation is measured separately.
- Timeouts are real observations, not extrapolations. Increase --timeout to finish larger workloads.
