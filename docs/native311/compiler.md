# Mozhi 3.11.0 — Compiler pipeline (advanced)

Status: experimental native profile; unsupported features are explicitly labeled.

UTF-8 source -> bounded tokens/Pratt AST -> type-directed lowering -> typed
mutable-slot MIR -> verifier -> optional O1 -> MZX. No C/JS source translation.
O0 is the default. O1 folds local constant copy/truthiness/branches and prunes
unreachable blocks, verifying before and after. Arithmetic-error operations are
not removed. SSA, CSE, inlining, global propagation and register allocation remain
unimplemented. The native profile is not equivalent to an optimizing Rust compiler.
