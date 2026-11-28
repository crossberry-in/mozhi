# Mozhi runtime measurements

Measured process wall time, including startup/loading/output. Lower is better.
C timings also include lexing/parsing; VM timings load precompiled bytecode.
Compilation is separate. No startup subtraction or Rust-equivalence claims.

Platform: `Linux-6.1.158+-x86_64-with-glibc2.36`

| Workload | N | Engine | Median ms | / Rust | / Python | Status |
| --- | ---: | --- | ---: | ---: | ---: | --- |
| startup | 0 | rust | 1.4125 | 1.0000 | 0.1304 | ok |
| startup | 0 | python | 10.8314 | 7.6683 | 1.0000 | ok |
| startup | 0 | c-before | 1.6248 | 1.1503 | 0.1500 | ok |
| startup | 0 | c-after | 1.6193 | 1.1464 | 0.1495 | ok |
| startup | 0 | vm-before | 1.5556 | 1.1013 | 0.1436 | ok |
| startup | 0 | vm-after | 1.5880 | 1.1243 | 0.1466 | ok |
| loops | 1000000 | rust | 1.7092 | 1.0000 | 0.0299 | ok |
| loops | 1000000 | python | 57.0942 | 33.4031 | 1.0000 | ok |
| loops | 1000000 | c-before | 140.5325 | 82.2190 | 2.4614 | ok |
| loops | 1000000 | c-after | 135.3406 | 79.1814 | 2.3705 | ok |
| loops | 1000000 | vm-before | 411.5049 | 240.7521 | 7.2075 | ok |
| loops | 1000000 | vm-after | 199.0249 | 116.4401 | 3.4859 | ok |
| loops | 10000000 | rust | 1.9138 | 1.0000 | 0.0041 | ok |
| loops | 10000000 | python | 467.1052 | 244.0784 | 1.0000 | ok |
| loops | 10000000 | c-before | 1406.0487 | 734.7083 | 3.0101 | ok |
| loops | 10000000 | c-after | 1326.6301 | 693.2093 | 2.8401 | ok |
| loops | 10000000 | vm-before | — | — | — | timeout |
| loops | 10000000 | vm-after | 1961.9294 | 1025.1749 | 4.2002 | ok |
| loops | 50000000 | rust | 1.7564 | 1.0000 | 0.0008 | ok |
| loops | 50000000 | python | 2295.0163 | 1306.6838 | 1.0000 | ok |
| loops | 50000000 | c-before | — | — | — | timeout |
| loops | 50000000 | c-after | — | — | — | timeout |
| loops | 50000000 | vm-before | — | — | — | timeout |
| loops | 50000000 | vm-after | — | — | — | timeout |
| loops | 100000000 | rust | 1.6075 | — | — | ok |
| loops | 100000000 | python | — | — | — | timeout |
| loops | 100000000 | c-before | — | — | — | timeout |
| loops | 100000000 | c-after | — | — | — | timeout |
| loops | 100000000 | vm-before | — | — | — | timeout |
| loops | 100000000 | vm-after | — | — | — | timeout |
| arithmetic | 1000000 | rust | 6.4939 | 1.0000 | 0.0594 | ok |
| arithmetic | 1000000 | python | 109.3253 | 16.8352 | 1.0000 | ok |
| arithmetic | 1000000 | c-before | 194.3758 | 29.9322 | 1.7780 | ok |
| arithmetic | 1000000 | c-after | 182.2592 | 28.0664 | 1.6671 | ok |
| arithmetic | 1000000 | vm-before | 545.3616 | 83.9810 | 4.9884 | ok |
| arithmetic | 1000000 | vm-after | 294.0401 | 45.2797 | 2.6896 | ok |
| arithmetic | 10000000 | rust | 49.3031 | 1.0000 | 0.0536 | ok |
| arithmetic | 10000000 | python | 920.1649 | 18.6634 | 1.0000 | ok |
| arithmetic | 10000000 | c-before | 1866.2061 | 37.8517 | 2.0281 | ok |
| arithmetic | 10000000 | c-after | 1747.3152 | 35.4403 | 1.8989 | ok |
| arithmetic | 10000000 | vm-before | — | — | — | timeout |
| arithmetic | 10000000 | vm-after | 2793.0837 | 56.6513 | 3.0354 | ok |
| arithmetic | 50000000 | rust | 236.0440 | — | — | ok |
| arithmetic | 50000000 | python | — | — | — | timeout |
| arithmetic | 50000000 | c-before | — | — | — | timeout |
| arithmetic | 50000000 | c-after | — | — | — | timeout |
| arithmetic | 50000000 | vm-before | — | — | — | timeout |
| arithmetic | 50000000 | vm-after | — | — | — | timeout |
| arithmetic | 100000000 | rust | 477.5968 | — | — | ok |
| arithmetic | 100000000 | python | — | — | — | timeout |
| arithmetic | 100000000 | c-before | — | — | — | timeout |
| arithmetic | 100000000 | c-after | — | — | — | timeout |
| arithmetic | 100000000 | vm-before | — | — | — | timeout |
| arithmetic | 100000000 | vm-after | — | — | — | timeout |
| calls | 1000000 | rust | 6.6902 | 1.0000 | 0.0577 | ok |
| calls | 1000000 | python | 115.8513 | 17.3167 | 1.0000 | ok |
| calls | 1000000 | c-before | 315.9884 | 47.2319 | 2.7275 | ok |
| calls | 1000000 | c-after | 313.6719 | 46.8856 | 2.7075 | ok |
| calls | 1000000 | vm-before | 1379.2215 | 206.1569 | 11.9051 | ok |
| calls | 1000000 | vm-after | 1105.0996 | 165.1830 | 9.5390 | ok |
| calls | 10000000 | rust | 45.1781 | 1.0000 | 0.0408 | ok |
| calls | 10000000 | python | 1106.3027 | 24.4876 | 1.0000 | ok |
| calls | 10000000 | c-before | 3290.7560 | 72.8396 | 2.9746 | ok |
| calls | 10000000 | c-after | 3242.4279 | 71.7699 | 2.9309 | ok |
| calls | 10000000 | vm-before | — | — | — | timeout |
| calls | 10000000 | vm-after | — | — | — | timeout |
| calls | 50000000 | rust | 220.1330 | — | — | ok |
| calls | 50000000 | python | — | — | — | timeout |
| calls | 50000000 | c-before | — | — | — | timeout |
| calls | 50000000 | c-after | — | — | — | timeout |
| calls | 50000000 | vm-before | — | — | — | timeout |
| calls | 50000000 | vm-after | — | — | — | timeout |
| calls | 100000000 | rust | 436.5792 | — | — | ok |
| calls | 100000000 | python | — | — | — | timeout |
| calls | 100000000 | c-before | — | — | — | timeout |
| calls | 100000000 | c-after | — | — | — | timeout |
| calls | 100000000 | vm-before | — | — | — | timeout |
| calls | 100000000 | vm-after | — | — | — | timeout |
| recursion | 1000000 | rust | 6.0282 | 1.0000 | 0.0097 | ok |
| recursion | 1000000 | python | 620.7073 | 102.9677 | 1.0000 | ok |
| recursion | 1000000 | c-before | 2348.9732 | 389.6655 | 3.7843 | ok |
| recursion | 1000000 | c-after | 2253.9136 | 373.8963 | 3.6312 | ok |
| recursion | 1000000 | vm-before | — | — | — | timeout |
| recursion | 1000000 | vm-after | — | — | — | timeout |
| recursion | 10000000 | rust | 39.4096 | — | — | ok |
| recursion | 10000000 | python | — | — | — | timeout |
| recursion | 10000000 | c-before | — | — | — | timeout |
| recursion | 10000000 | c-after | — | — | — | timeout |
| recursion | 10000000 | vm-before | — | — | — | timeout |
| recursion | 10000000 | vm-after | — | — | — | timeout |
| recursion | 50000000 | rust | 190.1429 | — | — | ok |
| recursion | 50000000 | python | — | — | — | timeout |
| recursion | 50000000 | c-before | — | — | — | timeout |
| recursion | 50000000 | c-after | — | — | — | timeout |
| recursion | 50000000 | vm-before | — | — | — | timeout |
| recursion | 50000000 | vm-after | — | — | — | timeout |
| recursion | 100000000 | rust | 376.3082 | — | — | ok |
| recursion | 100000000 | python | — | — | — | timeout |
| recursion | 100000000 | c-before | — | — | — | timeout |
| recursion | 100000000 | c-after | — | — | — | timeout |
| recursion | 100000000 | vm-before | — | — | — | timeout |
| recursion | 100000000 | vm-after | — | — | — | timeout |
| arrays | 1000000 | rust | 5.9149 | 1.0000 | 0.0357 | ok |
| arrays | 1000000 | python | 165.8773 | 28.0438 | 1.0000 | ok |
| arrays | 1000000 | c-before | 384.8193 | 65.0589 | 2.3199 | ok |
| arrays | 1000000 | c-after | 368.5665 | 62.3112 | 2.2219 | ok |
| arrays | 1000000 | vm-before | 1062.2643 | 179.5902 | 6.4039 | ok |
| arrays | 1000000 | vm-after | 521.8048 | 88.2182 | 3.1457 | ok |
| arrays | 10000000 | rust | 41.7336 | 1.0000 | 0.0268 | ok |
| arrays | 10000000 | python | 1555.8637 | 37.2808 | 1.0000 | ok |
| arrays | 10000000 | c-before | 3853.4817 | 92.3351 | 2.4767 | ok |
| arrays | 10000000 | c-after | 3682.6089 | 88.2408 | 2.3669 | ok |
| arrays | 10000000 | vm-before | — | — | — | timeout |
| arrays | 10000000 | vm-after | — | — | — | timeout |
| arrays | 50000000 | rust | 201.5063 | — | — | ok |
| arrays | 50000000 | python | — | — | — | timeout |
| arrays | 50000000 | c-before | — | — | — | timeout |
| arrays | 50000000 | c-after | — | — | — | timeout |
| arrays | 50000000 | vm-before | — | — | — | timeout |
| arrays | 50000000 | vm-after | — | — | — | timeout |
| arrays | 100000000 | rust | 413.8541 | — | — | ok |
| arrays | 100000000 | python | — | — | — | timeout |
| arrays | 100000000 | c-before | — | — | — | timeout |
| arrays | 100000000 | c-after | — | — | — | timeout |
| arrays | 100000000 | vm-before | — | — | — | timeout |
| arrays | 100000000 | vm-after | — | — | — | timeout |
| objects | 1000000 | rust | 72.9660 | 1.0000 | 0.4048 | ok |
| objects | 1000000 | python | 180.2707 | 2.4706 | 1.0000 | ok |
| objects | 1000000 | c-before | 410.1604 | 5.6213 | 2.2752 | ok |
| objects | 1000000 | c-after | 399.5154 | 5.4754 | 2.2162 | ok |
| objects | 1000000 | vm-before | 1056.4159 | 14.4782 | 5.8602 | ok |
| objects | 1000000 | vm-after | 680.7644 | 9.3299 | 3.7763 | ok |
| objects | 10000000 | rust | 722.6990 | 1.0000 | 0.4212 | ok |
| objects | 10000000 | python | 1715.9083 | 2.3743 | 1.0000 | ok |
| objects | 10000000 | c-before | — | — | — | timeout |
| objects | 10000000 | c-after | — | — | — | timeout |
| objects | 10000000 | vm-before | — | — | — | timeout |
| objects | 10000000 | vm-after | — | — | — | timeout |
| objects | 50000000 | rust | 3595.4954 | — | — | ok |
| objects | 50000000 | python | — | — | — | timeout |
| objects | 50000000 | c-before | — | — | — | timeout |
| objects | 50000000 | c-after | — | — | — | timeout |
| objects | 50000000 | vm-before | — | — | — | timeout |
| objects | 50000000 | vm-after | — | — | — | timeout |
| objects | 100000000 | rust | — | — | — | timeout |
| objects | 100000000 | python | — | — | — | not-run-reference-timeout |
| objects | 100000000 | c-before | — | — | — | not-run-reference-timeout |
| objects | 100000000 | c-after | — | — | — | not-run-reference-timeout |
| objects | 100000000 | vm-before | — | — | — | not-run-reference-timeout |
| objects | 100000000 | vm-after | — | — | — | not-run-reference-timeout |
| strings | 1000000 | rust | 3.7864 | 1.0000 | 0.0312 | ok |
| strings | 1000000 | python | 121.5044 | 32.0898 | 1.0000 | ok |
| strings | 1000000 | c-before | 466.8156 | 123.2878 | 3.8420 | ok |
| strings | 1000000 | c-after | 451.2557 | 119.1784 | 3.7139 | ok |
| strings | 1000000 | vm-before | 848.5526 | 224.1060 | 6.9837 | ok |
| strings | 1000000 | vm-after | 554.1983 | 146.3659 | 4.5611 | ok |
| strings | 10000000 | rust | 20.2618 | 1.0000 | 0.0187 | ok |
| strings | 10000000 | python | 1080.8841 | 53.3459 | 1.0000 | ok |
| strings | 10000000 | c-before | — | — | — | timeout |
| strings | 10000000 | c-after | — | — | — | timeout |
| strings | 10000000 | vm-before | — | — | — | timeout |
| strings | 10000000 | vm-after | — | — | — | timeout |
| strings | 50000000 | rust | 95.7454 | — | — | ok |
| strings | 50000000 | python | — | — | — | timeout |
| strings | 50000000 | c-before | — | — | — | timeout |
| strings | 50000000 | c-after | — | — | — | timeout |
| strings | 50000000 | vm-before | — | — | — | timeout |
| strings | 50000000 | vm-after | — | — | — | timeout |

## Before / after speedup

| Workload | N | C | VM |
| --- | ---: | ---: | ---: |
| startup | 0 | 1.003× | 0.980× |
| loops | 1000000 | 1.038× | 2.068× |
| loops | 10000000 | 1.060× | — |
| loops | 50000000 | — | — |
| loops | 100000000 | — | — |
| arithmetic | 1000000 | 1.066× | 1.855× |
| arithmetic | 10000000 | 1.068× | — |
| arithmetic | 50000000 | — | — |
| arithmetic | 100000000 | — | — |
| calls | 1000000 | 1.007× | 1.248× |
| calls | 10000000 | 1.015× | — |
| calls | 50000000 | — | — |
| calls | 100000000 | — | — |
| recursion | 1000000 | 1.042× | — |
| recursion | 10000000 | — | — |
| recursion | 50000000 | — | — |
| recursion | 100000000 | — | — |
| arrays | 1000000 | 1.044× | 2.036× |
| arrays | 10000000 | 1.046× | — |
| arrays | 50000000 | — | — |
| arrays | 100000000 | — | — |
| objects | 1000000 | 1.027× | 1.552× |
| objects | 10000000 | — | — |
| objects | 50000000 | — | — |
| objects | 100000000 | — | — |
| strings | 1000000 | 1.034× | 1.531× |
| strings | 10000000 | — | — |
| strings | 50000000 | — | — |

A speedup below 1 is a regression. Missing ratios are not successes.
Timeouts/error/mismatch rows are retained; medians require all timed samples.
Ratios require agreement between the independent Rust and Python references.

## Compilation seconds

```json
{
  "rust": 0.352152125,
  "vm/startup/0": 0.002341723,
  "vm/loops/1000000": 0.001981658,
  "vm/loops/10000000": 0.004275782,
  "vm/loops/50000000": 0.002226455,
  "vm/loops/100000000": 0.002112303,
  "vm/arithmetic/1000000": 0.002019982,
  "vm/arithmetic/10000000": 0.002707074,
  "vm/arithmetic/50000000": 0.002161551,
  "vm/arithmetic/100000000": 0.002481966,
  "vm/calls/1000000": 0.002221008,
  "vm/calls/10000000": 0.003087102,
  "vm/calls/50000000": 0.002181731,
  "vm/calls/100000000": 0.002123324,
  "vm/recursion/1000000": 0.002070656,
  "vm/recursion/10000000": 0.002364272,
  "vm/recursion/50000000": 0.002619235,
  "vm/recursion/100000000": 0.002249114,
  "vm/arrays/1000000": 0.002368278,
  "vm/arrays/10000000": 0.002193785,
  "vm/arrays/50000000": 0.002079656,
  "vm/arrays/100000000": 0.002161926,
  "vm/objects/1000000": 0.002210976,
  "vm/objects/10000000": 0.002184616,
  "vm/objects/50000000": 0.002043468,
  "vm/objects/100000000": 0.002166103,
  "vm/strings/1000000": 0.002686406,
  "vm/strings/10000000": 0.002151128,
  "vm/strings/50000000": 0.002045429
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
