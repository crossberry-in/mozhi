# Mozhi runtime measurements

Measured process wall time, including startup/loading/output. Lower is better.
C timings also include lexing/parsing; VM timings load precompiled bytecode.
Compilation is separate. No startup subtraction or Rust-equivalence claims.

Platform: `Linux-6.1.158+-x86_64-with-glibc2.36`

| Workload | N | Engine | Median ms | / Rust | / Python | Status |
| --- | ---: | --- | ---: | ---: | ---: | --- |
| loops | 100000 | rust | 1.7482 | 1.0000 | 0.1094 | ok |
| loops | 100000 | python | 15.9745 | 9.1377 | 1.0000 | ok |
| loops | 100000 | c-before | 18.0498 | 10.3248 | 1.1299 | ok |
| loops | 100000 | vm-before | 45.9218 | 26.2681 | 2.8747 | ok |
| loops | 100000 | vm-after | 21.0627 | 12.0482 | 1.3185 | ok |
| arithmetic | 100000 | rust | 2.5937 | 1.0000 | 0.1160 | ok |
| arithmetic | 100000 | python | 22.3535 | 8.6185 | 1.0000 | ok |
| arithmetic | 100000 | c-before | 22.0684 | 8.5086 | 0.9872 | ok |
| arithmetic | 100000 | vm-before | 64.7480 | 24.9640 | 2.8966 | ok |
| arithmetic | 100000 | vm-after | 32.1530 | 12.3968 | 1.4384 | ok |
| calls | 100000 | rust | 2.0927 | 1.0000 | 0.0916 | ok |
| calls | 100000 | python | 22.8520 | 10.9199 | 1.0000 | ok |
| calls | 100000 | c-before | 36.4883 | 17.4361 | 1.5967 | ok |
| calls | 100000 | vm-before | 147.4215 | 70.4461 | 6.4512 | ok |
| calls | 100000 | vm-after | 123.3955 | 58.9652 | 5.3998 | ok |
| recursion | 100000 | rust | 2.0330 | 1.0000 | 0.0280 | ok |
| recursion | 100000 | python | 72.6680 | 35.7438 | 1.0000 | ok |
| recursion | 100000 | c-before | 228.9298 | 112.6057 | 3.1504 | ok |
| recursion | 100000 | vm-before | 1347.2661 | 662.6914 | 18.5400 | ok |
| recursion | 100000 | vm-after | 1246.1327 | 612.9460 | 17.1483 | ok |
| arrays | 100000 | rust | 2.0661 | 1.0000 | 0.0780 | ok |
| arrays | 100000 | python | 26.4852 | 12.8189 | 1.0000 | ok |
| arrays | 100000 | c-before | 40.2276 | 19.4703 | 1.5189 | ok |
| arrays | 100000 | vm-before | 104.5861 | 50.6200 | 3.9488 | ok |
| arrays | 100000 | vm-after | 53.3197 | 25.8069 | 2.0132 | ok |
| objects | 100000 | rust | 8.7722 | 1.0000 | 0.3130 | ok |
| objects | 100000 | python | 28.0281 | 3.1951 | 1.0000 | ok |
| objects | 100000 | c-before | 42.4347 | 4.8374 | 1.5140 | ok |
| objects | 100000 | vm-before | 107.5257 | 12.2576 | 3.8363 | ok |
| objects | 100000 | vm-after | 70.6351 | 8.0522 | 2.5202 | ok |
| strings | 100000 | rust | 1.9540 | 1.0000 | 0.0843 | ok |
| strings | 100000 | python | 23.1916 | 11.8687 | 1.0000 | ok |
| strings | 100000 | c-before | 48.9168 | 25.0340 | 2.1092 | ok |
| strings | 100000 | vm-before | 84.0168 | 42.9970 | 3.6227 | ok |
| strings | 100000 | vm-after | 59.0886 | 30.2396 | 2.5478 | ok |
| fibonacci | 100000 | rust | 2.0081 | 1.0000 | 0.1072 | ok |
| fibonacci | 100000 | python | 18.7239 | 9.3242 | 1.0000 | ok |
| fibonacci | 100000 | c-before | 28.9072 | 14.3953 | 1.5439 | ok |
| fibonacci | 100000 | vm-before | 77.0678 | 38.3786 | 4.1160 | ok |
| fibonacci | 100000 | vm-after | 35.8437 | 17.8496 | 1.9143 | ok |
| allocation | 100000 | rust | 2.1385 | 1.0000 | 0.0737 | ok |
| allocation | 100000 | python | 29.0075 | 13.5642 | 1.0000 | ok |
| allocation | 100000 | c-before | 60.5271 | 28.3031 | 2.0866 | ok |
| allocation | 100000 | vm-before | 133.6806 | 62.5104 | 4.6085 | ok |
| allocation | 100000 | vm-after | 90.0541 | 42.1102 | 3.1045 | ok |

## Before / after speedup

| Workload | N | C | VM |
| --- | ---: | ---: | ---: |
| loops | 100000 | — | 2.180× |
| arithmetic | 100000 | — | 2.014× |
| calls | 100000 | — | 1.195× |
| recursion | 100000 | — | 1.081× |
| arrays | 100000 | — | 1.961× |
| objects | 100000 | — | 1.522× |
| strings | 100000 | — | 1.422× |
| fibonacci | 100000 | — | 2.150× |
| allocation | 100000 | — | 1.484× |

A speedup below 1 is a regression. Missing ratios are not successes.
Timeouts/error/mismatch rows are retained; medians require all timed samples.
Ratios require agreement between the independent Rust and Python references.

## Compilation seconds

```json
{
  "rust": 0.351479537,
  "vm/loops/100000": 0.002192199,
  "vm/arithmetic/100000": 0.002854463,
  "vm/calls/100000": 0.00253295,
  "vm/recursion/100000": 0.001943172,
  "vm/arrays/100000": 0.001958877,
  "vm/objects/100000": 0.002050411,
  "vm/strings/100000": 0.002026875,
  "vm/fibonacci/100000": 0.002246697,
  "vm/allocation/100000": 0.002185407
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
