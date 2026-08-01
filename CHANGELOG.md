# Changelog

All notable changes to the Mozhi programming language will be documented in this file.

---

## [0.1.0] — 2026-08-01

### Added — Monorepo Structure

Complete Rust workspace with 28 crates:

**Compiler (12 crates):**
- `mozhi-lexer` — Tokenizer for Mozhi source code
- `mozhi-parser` — Recursive descent + Pratt expression parser
- `mozhi-ast` — Abstract Syntax Tree definitions
- `mozhi-semantic` — Scope resolution, type checking
- `mozhi-optimizer` — Dead code elimination, constant folding, inlining
- `mozhi-codegen` — IR and bytecode generation
- `mozhi-backend-llvm` — LLVM native code backend
- `mozhi-backend-wasm` — WebAssembly backend
- `mozhi-backend-c` — C transpiler backend
- `mozhi-backend-native` — Direct machine code backend
- `mozhi-diagnostics` — Error messages, source locations, hints
- `mozhi` (main) — Compiler binary entry point

**Runtime (9 crates):**
- `mozhi-memory` — Memory allocator, arena, memory pool
- `mozhi-gc` — Mark-sweep garbage collector
- `mozhi-threads` — OS thread management
- `mozhi-async` — Async runtime, task scheduler, futures
- `mozhi-io` — I/O operations (stdin, stdout, files)
- `mozhi-fs` — Filesystem operations
- `mozhi-net` — TCP, UDP, HTTP, WebSocket, DNS, TLS
- `mozhi-time` — Timestamps, durations, sleep
- `mozhi-process` — Process spawning, pipes, signals

**CLI Tools (7 crates):**
- `mozhi-cli` — Command-line interface
- `mozhi-package` — Package manager
- `mozhi-formatter` — Code formatter
- `mozhi-linter` — Static analysis linter
- `mozhi-language-server` — LSP server
- `mozhi-debugger` — Source-level debugger
- `mozhi-repl` — Interactive REPL

**Standard Library (13 modules in Mozhi .mz):**
- `std/core` — Built-in functions (echo, len, typeof, type conversions)
- `std/math` — Math functions (abs, pow, factorial, gcd, is_prime, fibonacci)
- `std/string` — String operations (upper, lower, trim, split, replace)
- `std/collections` — Array operations (sort, sum, max, min, contains)
- `std/json` — JSON parser (stub)
- `std/http` — HTTP client (stub)
- `std/crypto` — Cryptography (stub)
- `std/random` — Random numbers (stub)
- `std/os` — OS interface (stub)
- `std/regex` — Regular expressions (stub)
- `std/path` — Path manipulation (stub)
- `std/datetime` — Date and time (stub)
- `std/testing` — Testing framework (assert_eq, assert_ne, run_tests)

**Editor Extensions:**
- `editor/vscode/` — VS Code extension (TypeScript)
- `editor/neovim/` — Neovim plugin (Lua)
- `editor/zed/` — Zed extension (Rust/JSON)
