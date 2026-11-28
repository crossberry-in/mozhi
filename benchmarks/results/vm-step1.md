# Mozhi runtime measurements

Measured process wall time, including startup/loading/output. Lower is better.
C timings also include lexing/parsing; VM timings load precompiled bytecode.
Compilation is separate. No startup subtraction or Rust-equivalence claims.

Platform: `Linux-6.1.158+-x86_64-with-glibc2.36`

| Workload | N | Engine | Median ms | / Rust | / Python | Status |
| --- | ---: | --- | ---: | ---: | ---: | --- |
| loops | 100000 | rust | 1.6871 | 1.0000 | 0.1041 | ok |
| loops | 100000 | python | 16.2006 | 9.6025 | 1.0000 | ok |
| loops | 100000 | c-before | 16.2919 | 9.6566 | 1.0056 | ok |
| loops | 100000 | vm-before | 47.5289 | 28.1717 | 2.9338 | ok |
| loops | 100000 | vm-after | 22.0160 | 13.0495 | 1.3590 | ok |
| arithmetic | 100000 | rust | 2.1443 | 1.0000 | 0.0970 | ok |
| arithmetic | 100000 | python | 22.1005 | 10.3066 | 1.0000 | ok |
| arithmetic | 100000 | c-before | 24.7173 | 11.5270 | 1.1184 | ok |
| arithmetic | 100000 | vm-before | 55.9788 | 26.1058 | 2.5329 | ok |
| arithmetic | 100000 | vm-after | 29.1205 | 13.5804 | 1.3176 | ok |
| calls | 100000 | rust | 2.0875 | 1.0000 | 0.0877 | ok |
| calls | 100000 | python | 23.8010 | 11.4014 | 1.0000 | ok |
| calls | 100000 | c-before | 34.6590 | 16.6027 | 1.4562 | ok |
| calls | 100000 | vm-before | 139.9400 | 67.0356 | 5.8796 | ok |
| calls | 100000 | vm-after | 137.0810 | 65.6660 | 5.7595 | ok |
| recursion | 100000 | rust | 2.0434 | 1.0000 | 0.0285 | ok |
| recursion | 100000 | python | 71.8163 | 35.1460 | 1.0000 | ok |
| recursion | 100000 | c-before | 230.0795 | 112.5981 | 3.2037 | ok |
| recursion | 100000 | vm-before | 1267.8703 | 620.4804 | 17.6543 | ok |
| recursion | 100000 | vm-after | 1553.3573 | 760.1942 | 21.6296 | ok |
| arrays | 100000 | rust | 2.1062 | 1.0000 | 0.0766 | ok |
| arrays | 100000 | python | 27.4935 | 13.0536 | 1.0000 | ok |
| arrays | 100000 | c-before | 40.4014 | 19.1821 | 1.4695 | ok |
| arrays | 100000 | vm-before | 106.7209 | 50.6698 | 3.8817 | ok |
| arrays | 100000 | vm-after | 53.4474 | 25.3762 | 1.9440 | ok |
| objects | 100000 | rust | 9.5735 | 1.0000 | 0.2294 | ok |
| objects | 100000 | python | 41.7389 | 4.3598 | 1.0000 | ok |
| objects | 100000 | c-before | 43.1964 | 4.5121 | 1.0349 | ok |
| objects | 100000 | vm-before | 117.5680 | 12.2805 | 2.8167 | ok |
| objects | 100000 | vm-after | 79.7265 | 8.3278 | 1.9101 | ok |
| strings | 100000 | rust | 1.9033 | 1.0000 | 0.0768 | ok |
| strings | 100000 | python | 24.7908 | 13.0249 | 1.0000 | ok |
| strings | 100000 | c-before | 51.5723 | 27.0958 | 2.0803 | ok |
| strings | 100000 | vm-before | 88.6161 | 46.5584 | 3.5746 | ok |
| strings | 100000 | vm-after | 55.4452 | 29.1306 | 2.2365 | ok |
| fibonacci | 100000 | rust | 2.1085 | 1.0000 | 0.1082 | ok |
| fibonacci | 100000 | python | 19.4870 | 9.2419 | 1.0000 | ok |
| fibonacci | 100000 | c-before | 32.0318 | 15.1914 | 1.6438 | ok |
| fibonacci | 100000 | vm-before | 77.9817 | 36.9836 | 4.0017 | ok |
| fibonacci | 100000 | vm-after | 37.2919 | 17.6860 | 1.9137 | ok |
| allocation | 100000 | rust | 2.4182 | 1.0000 | 0.0780 | ok |
| allocation | 100000 | python | 31.0148 | 12.8258 | 1.0000 | ok |
| allocation | 100000 | c-before | 62.5862 | 25.8817 | 2.0179 | ok |
| allocation | 100000 | vm-before | 138.0264 | 57.0790 | 4.4503 | ok |
| allocation | 100000 | vm-after | 89.6908 | 37.0905 | 2.8919 | ok |

## Before / after speedup

| Workload | N | C | VM |
| --- | ---: | ---: | ---: |
| loops | 100000 | — | 2.159× |
| arithmetic | 100000 | — | 1.922× |
| calls | 100000 | — | 1.021× |
| recursion | 100000 | — | 0.816× |
| arrays | 100000 | — | 1.997× |
| objects | 100000 | — | 1.475× |
| strings | 100000 | — | 1.598× |
| fibonacci | 100000 | — | 2.091× |
| allocation | 100000 | — | 1.539× |

A speedup below 1 is a regression. Missing ratios are not successes.
Timeouts/error/mismatch rows are retained; medians require all timed samples.
Ratios require agreement between the independent Rust and Python references.

## Compilation seconds

```json
{
  "rust": 0.353050535,
  "vm/loops/100000": 0.002181162,
  "vm/arithmetic/100000": 0.002412204,
  "vm/calls/100000": 0.001973213,
  "vm/recursion/100000": 0.002347538,
  "vm/arrays/100000": 0.002494351,
  "vm/objects/100000": 0.00210233,
  "vm/strings/100000": 0.002202152,
  "vm/fibonacci/100000": 0.002161149,
  "vm/allocation/100000": 0.002359825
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
