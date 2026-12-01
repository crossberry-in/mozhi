# Mozhi 3.11.0 — Benchmarking and reproducibility

Status: experimental native profile; unsupported features are explicitly labeled.

Separate build, startup, frontend, verification, serialization, engine setup,
first-call/JIT and warm execution. Verify outputs and retain raw samples, compiler
flags and hardware details. Use median and p95 only with meaningful sample counts.
The repository benchmarks/native311.py compares an integer LCG with C and Rust;
small CLI measurements are dominated by startup. Warm in-process timings are NOT
directly comparable with CLI timings. No C/Rust parity or 0.002ms guarantee.
Memory/collection workloads remain blocked by missing heap implementation.
