# Mozhi 3.11.0 — Native JIT

Status: experimental native profile; unsupported features are explicitly labeled.

Functions compile on first call; OnceLock caches success or failure for the
Engine lifetime. Active Arc ownership prevents code reclamation during calls.
Memory is written RW then finalized RX, never intentionally RWX. Linux denies
executable memory -> explicit JIT error, no interpreter or compiler fallback.
The x64 and ARM64 backends use checked native integer arithmetic/comparison fast
paths with guards and helper slow paths for float/overflow. Values still reside
in stack slots between operations; this is NOT register allocation. The new ARM64
Phase-1 fast paths are instruction-emulation tested; actual ARM hardware validation
and native before/after timings remain pending. See mz help arm64-integers. Unwind/debug metadata and generated
code sanitizer instrumentation are missing; TSan findings remain unresolved.

Example (integer native path plus guarded overflow helper):
```mozhi
echo(7*6) echo(-2<1) echo(9223372036854775807+1)
```

Expected output:
```text
42
true
9.22337e+18
```
