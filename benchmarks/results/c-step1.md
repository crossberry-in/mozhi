# Mozhi runtime measurements

Measured process wall time, including startup/loading/output. Lower is better.
C timings also include lexing/parsing; VM timings load precompiled bytecode.
Compilation is separate. No startup subtraction or Rust-equivalence claims.

Platform: `Linux-6.1.158+-x86_64-with-glibc2.36`

| Workload | N | Engine | Median ms | / Rust | / Python | Status |
| --- | ---: | --- | ---: | ---: | ---: | --- |
| loops | 100000 | rust | 1.6872 | 1.0000 | 0.1046 | ok |
| loops | 100000 | python | 16.1274 | 9.5587 | 1.0000 | ok |
| loops | 100000 | c-before | 15.6838 | 9.2958 | 0.9725 | ok |
| loops | 100000 | c-after | 14.9200 | 8.8430 | 0.9251 | ok |
| loops | 100000 | vm-before | 43.0840 | 25.5358 | 2.6715 | ok |
| loops | 100000 | vm-after | 21.2935 | 12.6206 | 1.3203 | ok |
| arithmetic | 100000 | rust | 2.0931 | 1.0000 | 0.1025 | ok |
| arithmetic | 100000 | python | 20.4200 | 9.7559 | 1.0000 | ok |
| arithmetic | 100000 | c-before | 20.1471 | 9.6255 | 0.9866 | ok |
| arithmetic | 100000 | c-after | 19.3366 | 9.2383 | 0.9469 | ok |
| arithmetic | 100000 | vm-before | 53.5259 | 25.5725 | 2.6212 | ok |
| arithmetic | 100000 | vm-after | 29.5999 | 14.1417 | 1.4496 | ok |
| calls | 100000 | rust | 2.0842 | 1.0000 | 0.0979 | ok |
| calls | 100000 | python | 21.2885 | 10.2142 | 1.0000 | ok |
| calls | 100000 | c-before | 33.7397 | 16.1882 | 1.5849 | ok |
| calls | 100000 | c-after | 32.8736 | 15.7727 | 1.5442 | ok |
| calls | 100000 | vm-before | 141.7501 | 68.0113 | 6.6585 | ok |
| calls | 100000 | vm-after | 111.7567 | 53.6206 | 5.2496 | ok |
| recursion | 100000 | rust | 2.0777 | 1.0000 | 0.0290 | ok |
| recursion | 100000 | python | 71.7584 | 34.5379 | 1.0000 | ok |
| recursion | 100000 | c-before | 233.7301 | 112.4962 | 3.2572 | ok |
| recursion | 100000 | c-after | 219.7504 | 105.7676 | 3.0624 | ok |
| recursion | 100000 | vm-before | 1269.1527 | 610.8533 | 17.6865 | ok |
| recursion | 100000 | vm-after | 1240.9895 | 597.2981 | 17.2940 | ok |
| arrays | 100000 | rust | 2.0599 | 1.0000 | 0.0772 | ok |
| arrays | 100000 | python | 26.6746 | 12.9493 | 1.0000 | ok |
| arrays | 100000 | c-before | 39.5335 | 19.1917 | 1.4821 | ok |
| arrays | 100000 | c-after | 38.2579 | 18.5724 | 1.4342 | ok |
| arrays | 100000 | vm-before | 105.6612 | 51.2937 | 3.9611 | ok |
| arrays | 100000 | vm-after | 54.3512 | 26.3850 | 2.0376 | ok |
| strings | 100000 | rust | 2.0350 | 1.0000 | 0.0913 | ok |
| strings | 100000 | python | 22.2918 | 10.9543 | 1.0000 | ok |
| strings | 100000 | c-before | 47.3800 | 23.2829 | 2.1254 | ok |
| strings | 100000 | c-after | 47.9856 | 23.5805 | 2.1526 | ok |
| strings | 100000 | vm-before | 80.0176 | 39.3213 | 3.5896 | ok |
| strings | 100000 | vm-after | 56.2616 | 27.6474 | 2.5239 | ok |

## Before / after speedup

| Workload | N | C | VM |
| --- | ---: | ---: | ---: |
| loops | 100000 | 1.051× | 2.023× |
| arithmetic | 100000 | 1.042× | 1.808× |
| calls | 100000 | 1.026× | 1.268× |
| recursion | 100000 | 1.064× | 1.023× |
| arrays | 100000 | 1.033× | 1.944× |
| strings | 100000 | 0.987× | 1.422× |

A speedup below 1 is a regression. Missing ratios are not successes.
Timeouts/error/mismatch rows are retained; medians require all timed samples.
Ratios require agreement between the independent Rust and Python references.

## Compilation seconds

```json
{
  "rust": 0.323162593,
  "vm/loops/100000": 0.002231129,
  "vm/arithmetic/100000": 0.002227087,
  "vm/calls/100000": 0.002290445,
  "vm/recursion/100000": 0.001936038,
  "vm/arrays/100000": 0.002616917,
  "vm/strings/100000": 0.002026024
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
