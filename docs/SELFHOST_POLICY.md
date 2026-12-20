# Mozhi-Only Core Development with External Native Packages

Repository: `crossberry-in/mozhi`. This document records the governing architecture policy for the self-hosted reconstruction (user directive, adopted as repo policy). It complements `docs/SELFHOST_AUDIT.md` (Phase 1 audit) and `docs/MZ_SAFE.md` (memory-safety roadmap).

## Core rule

Build the complete Mozhi programming language and compiler using Mozhi (`.mz`) itself. External reusable packages and system libraries may be implemented in other languages when technically necessary.

## 1. Mozhi core — strictly `.mz`

The following must be implemented exclusively in Mozhi:

- Lexer and tokenizer
- Parser and AST
- Semantic analyzer
- Type checker
- MIR generation and verification
- Ownership and borrow checker
- Memory safety
- Optimizer
- Native code generator
- Compiler driver
- Mozhi runtime architecture
- Self-hosting and bootstrap logic

These components must not be implemented in Rust, C, C++, or other languages. (Transitionary bootstrap implementations may exist temporarily and are tracked for removal in Phase 5 of the self-hosting roadmap; the end state admits no exceptions.)

## 2. External packages — other languages allowed

Rust, C, C++, Zig, Assembly, or other suitable languages may be used for independent reusable packages when necessary: compression, cryptography, networking, database drivers, file-format parsers, image processing, audio processing, OS bindings, hardware acceleration, SIMD implementations, native system interfaces, memory allocation primitives, threading primitives.

## 3. Package integration requirements

Every external package must:

1. Have an independent repository or reusable package structure.
2. Provide a stable public API.
3. Support ARM64, x86_64, and RISC-V64 where practical.
4. Provide a documented ABI.
5. Include versioning and compatibility information.
6. Include automated tests.
7. Provide prebuilt binaries where appropriate.
8. Support integration with Mozhi through a documented FFI or package interface.

Prefer existing high-quality packages over rewriting established libraries.

## 4. Mozhi package ecosystem

For every required external capability:

1. Search for existing Mozhi packages.
2. Check existing package repositories.
3. Reuse compatible packages.
4. Improve existing packages when necessary.
5. Create a new reusable package only when no suitable package exists.
6. Integrate and test the package through Mozhi.

Avoid duplicate packages and unnecessary dependencies.

## 5. FFI architecture

The FFI and package-loading architecture must be implemented in Mozhi, supporting: the C ABI; Rust libraries exposed through the C ABI; C++ libraries exposed through stable C wrappers; Zig libraries through compatible interfaces; native shared libraries; static libraries; MZX-compatible package integration.

External package implementations must never become hidden replacements for the Mozhi compiler.

## 6. Strict separation

Allowed:

- Rust-based compression package
- C-based cryptography package
- C++ image-processing package
- Zig-based system package

Not allowed:

- Rust-based Mozhi parser
- C++-based Mozhi optimizer
- Rust-based MIR compiler
- C-based replacement for the Mozhi compiler frontend
- External-language implementation of Mozhi's core compiler architecture

## 7. Final goal

Mozhi remains a Mozhi-written programming language and compiler. Other languages are permitted only as external package implementation technologies, system dependencies, and reusable native libraries.

- Core compiler: 100% Mozhi.
- External packages: best suitable implementation language.
- Final architecture: Mozhi self-hosted with native package interoperability.

## Implementation status against this policy

| Core component | Status |
|---|---|
| Lexer | **`.mz` — `selfhost/frontend/lexer.mz` (stage 3 complete: production token set incl. `=>`/`...`, UTF-8 byte-safe strings, tested)** |
| Parser + AST | **`.mz` — `selfhost/frontend/parser.mz` (stage 3 complete: full production grammar incl. match + rest params; differential-tested against the production parser on 47 files, 3,668 assertions — see `docs/SELFHOST_STAGE3.md`)** |
| Semantic / types | `.mz` — planned; MZ-Safe Phases 2–5 land here |
| MIR generation | `.mz` — planned (`native/mir_model.mz` already models opcodes in Mozhi) |
| MIR verification | `.mz` — `native/mir_verify.mz` (complete, differential-tested) |
| Ownership/borrow checker | `.mz` — MZ-Safe track; Rust verifier is the bootstrap oracle |
| Optimizer | `.mz` — backend passes exist in `native/opt_*.mz`; frontend IR passes planned |
| Native code generator | `.mz` — `native/target_{x86_64,arm64,riscv64}.mz` (working, differential-tested) |
| Compiler driver | `.mz` — planned |
| Runtime architecture | `.mz` — planned; OS access via external packages/FFI |
| Bootstrap logic | `.mz` — planned (Phase 4 of the self-hosting roadmap) |

Bootstrap substrate today: the C++ interpreter executes `.mz` source (audit §1); the Rust `compiler/frontend` is a temporary scalar frontend explicitly classified as legacy under §6 and slated for replacement, not extension.
