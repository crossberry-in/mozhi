# Verified native LCG benchmark

Iterations: 500,000,000; output: `3673082389`.
1 warmup(s), 5 measured runs; medians, compilation excluded.

CPU: Intel(R) Xeon(R) Processor @ 2.60GHz; architecture: x86_64.

| Engine | Median seconds | Speedup vs before | Binary bytes | Compile seconds |
|---|---:|---:|---:|---:|
| before | 45.025956 | 1.00x | 16104 | 0.050806 |
| after | 0.607910 | 74.07x | 16056 | 0.039828 |
| c | 0.608669 | 73.97x | 15968 | 0.039642 |
| rust | 0.077514 | 580.88x | 3974544 | 0.135284 |

C: `cc -std=c11 -O3 -ffp-contract=off ... -lm`; Rust: `/home/user/mozhi/interpreter/build/native-opt/tools/rustc/package/rustc/bin/rustc --edition=2021 -C opt-level=3`.

All warmups and measured outputs were verified. No host-specific tuning, cached answers or estimated timings.
Before/after C, source fingerprints and all raw samples accompany this report.
One scalar benchmark is not evidence of full-language parity or universal speed.
