# Stage 5 — Two-Stage Bootstrap Report

Branch: `tera/3.20.0-tera-driver`. Machine-checked by
`selfhost/frontend/bootstrap_test.mz` (all assertions pass). The design
constraint is stated once and drives everything below: **the MIR scalar
profile is shared with the production Rust toolchain** (its interchange
and binary formats, its `Type` enum Number/Bool/String/Owned/Ref). The
driver cannot compile constructs that profile does not represent without
breaking byte-compatibility with the production toolchain — which is a
pinned compatibility baseline of this whole line.

## What "two-stage bootstrap" means here

Stage 1 — the bootstrap substrate (C++ interpreter) runs the .mz
driver; the driver compiles the scalar corpus to interchange documents.

Stage 2 — the compiled form feeds the next generation: each interchange
document travels the **full binary round trip**
(interchange → binary MIR 1.0 payload → MZX 2.0 container → decode →
module map → interchange re-emission), and the re-emitted next-generation
interchange is asserted **byte-identical** with the previous generation.
Zero drift between generations.

Stage 3 — the whole chain runs twice in the same test; the two
containers are byte-compared. The bootstrap is deterministic (no hidden
state, no timestamps — the container layout has none).

Result: **VERIFIED for the scalar corpus** (8 programs, all three stages).

## Self-compilation boundary — machine-checked, not prose

All 14 of the pipeline's own sources (driver.mz, mzc.mz, modload.mz,
binfmt.mz, mirbin.mz, mir_interp.mz, opt.mz, opt_copy_prop.mz,
semantic.mz, mir_check.mz, mir_safety.mz, parser.mz, lexer.mz, mir.mz)
are run through the real CLI (`mzc.mz check`, one child process each) in
`bootstrap_test.mz`. Result:

- **14/14 pass lex, parse and semantic analysis** over their merged
  import closures — the driver fully understands its own language up to
  the lowering gate. (Single-file semantic checks are not how the driver
  compiles; the merge must run first — cross-module calls are resolved
  by the merged program.)
- **14/14 stop at the lowering gate** with SHM-coded refusals, exactly
  the two shapes:
  - `SHM001` — constructs the shared profile has no representation for:
    array literals, map literals, `null`;
  - `SHM008` — substrate builtin calls (`len`, `args`, `echo`, …) that
    are outside the MIR function universe (the MIR `call` instruction
    targets the module's own function table; builtins would need
    first-class representation).
- The refusal text names the offending construct — no silent skipping,
  no partial lowering.

**Status: BLOCKED — exact missing capabilities, upstream decision
required:**

1. Array/map literal slots in the MIR type system (the production Rust
   `Type` enum would need a `List`/`Map` representation, the interchange
   a slot tag, the binary format a encoding — all three sides in lock
   step, or the byte-compatibility contract breaks).
2. A builtin-call encoding (either lowering substrate builtins to
   importable MZX-style exports, or reserving a call-op range for them).

Until one of these lands, "Mozhi compiles Mozhi" remains true at the
language level (the driver parses and semantically understands every
line of its own implementation) and blocked at the code-generation
level, **and the same boundary exists on the production side** — the
production Rust toolchain could not compile the driver's sources either.

## Why this is the honest reading of the mission

The mission requires "Never claim self-hosting is complete until the
bootstrap process passes reproducibly." The reproducible part that the
substrate supports — corpus compile → binary form → next generation →
byte-identical re-emission, plus determinism — passes. The part that
requires the profile extension is blocked with the exact missing APIs
named above, is verified to be blocked for every pipeline source
(machine-checked), and is not claimed anywhere as complete.

## Evidence pointers

- `selfhost/frontend/bootstrap_test.mz` — the three stages + the matrix
  (run: `../../interpreter/build/mozhi bootstrap_test.mz`).
- `selfhost/frontend/diff_test.mz` — byte-level evidence that the
  compiled form is exact (container byte-identity with the production
  toolchain, corruption detection, round trips).
- `docs/tera/STAGE5_SOURCE_AUDIT.md` §4.2 — the original blocker
  experiment (`mzc.mz build driver.mz` → SHM001 'array literal').
