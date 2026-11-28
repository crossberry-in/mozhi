# Mozhi 3.11.0 — ARM64 integer fast paths (Phase 1)

Status: experimental; implemented and instruction-emulation tested. Actual ARM64
hardware execution and before/after ARM timings remain pending. No speedup claim.

Linux AArch64 emits guarded signed i64 addition, subtraction, multiplication and
all six numeric comparisons. Both operands must have the integer tag. ADDS/SUBS
check signed overflow; MUL/SMULH check that the high half is the sign extension
of the low half. Overflow, floats and mixed operands use the same checked runtime
helpers as before. Division/remainder paths, errors, fuel and limits are unchanged.

Example:
```mozhi
echo(7+6) echo(7-9) echo(-2<1)
echo(9223372036854775807+1)
echo(1+1.5)
```
Expected output:
```text
13
-2
true
9.22337e+18
2.5
```

Overflow promotes using existing binary64 semantics; it does not wrap. Integer
comparisons remain signed and exact; mixed comparisons retain existing float
conversion. Division by zero remains RUNTIME002, and floating remainder remains
unsupported (RT001). NaN, infinity and signed-zero semantics are unchanged.

The emitter reads both inputs and checks all guards before writing a destination,
including aliased arithmetic slots. Only caller-saved scratch registers x9..x12
are used. Stack layout, preserved registers, block fuel calls, W^X and instruction
cache synchronization are unchanged. No register allocation, fuel optimization,
AOT, new mode, MZX change or runtime ABI change is introduced.

Backend instruction tests and shared runtime differential tests run through cargo
test. The optional tests/native311_arm64_emulation_test.py executes exported probe
functions with test-only Unicorn; it is not an engine, hardware validation or a
performance measurement. No emulator dependency is required to build/run Mozhi.

Reproducible native before/after testing uses benchmarks/native311_arm64.py and
the native311_integer_bench Rust example. It verifies outputs and exact fuel-block
counts, reports raw warm timings and medians, first/JIT times and generated-code
size. The default includes the 10-million-step LCG. See
../NATIVE_311_ARM64_INTEGER_REPORT.md for commands, static helper-call counts,
executed checks and outstanding hardware gates. The --allow-host-control flag is
only for harness checks on other architectures, never ARM performance evidence.
