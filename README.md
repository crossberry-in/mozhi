# Mozhi Programming Language

<div align="center">

**A fast, safe, modern programming language.**

Written in Rust. Standard library in Mozhi.

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Version: 0.1.0](https://img.shields.io/badge/Version-0.1.0-green.svg)](CHANGELOG.md)
[![Language: Rust](https://img.shields.io/badge/Built%20with-Rust-orange.svg)](https://www.rust-lang.org)

</div>

---

## Repository Structure

```
mozhi/
├── compiler/              Rust — Lexer, Parser, AST, Semantic, Optimizer, Codegen, Backends
│   ├── lexer/
│   ├── parser/
│   ├── ast/
│   ├── semantic/
│   ├── optimizer/
│   ├── codegen/
│   ├── backend/
│   │   ├── llvm/          LLVM backend (native code)
│   │   ├── wasm/          WebAssembly backend
│   │   ├── c/             C transpiler backend
│   │   └── native/        Direct native codegen
│   ├── diagnostics/
│   └── main/              Compiler binary
│
├── runtime/               Rust — Runtime system
│   ├── memory/            Memory allocator
│   ├── gc/                Garbage collector
│   ├── threads/           Thread management
│   ├── async/             Async runtime (task scheduler, futures)
│   ├── io/                I/O operations
│   ├── fs/                Filesystem
│   ├── net/               Networking (TCP, UDP, HTTP)
│   ├── time/              Time and timers
│   └── process/           Process management
│
├── std/                   Mozhi (.mz) — Standard library
│   ├── core/              Built-in functions
│   ├── math/              Math functions
│   ├── string/            String operations
│   ├── collections/       Arrays, maps, sets
│   ├── json/              JSON parser
│   ├── http/              HTTP client
│   ├── crypto/            Cryptography
│   ├── random/            Random numbers
│   ├── os/                OS interface
│   ├── regex/             Regular expressions
│   ├── path/              Path manipulation
│   ├── datetime/          Date and time
│   └── testing/           Testing framework
│
├── cli/                   Rust — Command-line interface
├── package/               Rust — Package manager
├── formatter/             Rust — Code formatter
├── linter/                Rust — Linter
├── language-server/       Rust — LSP server
├── debugger/              Rust — Debugger
├── repl/                  Rust — Read-Eval-Print Loop
│
├── editor/                Editor extensions
│   ├── vscode/            VS Code extension (TypeScript)
│   ├── neovim/            Neovim plugin (Lua)
│   └── zed/               Zed extension (Rust/JSON)
│
├── docs/                  Documentation (Markdown)
├── examples/              Example programs (.mz)
├── tests/                 Test suite (.mz + Rust)
├── benchmarks/            Benchmarks (.mz)
├── scripts/               Build/utility scripts
├── tools/                 Development tools
│
├── Cargo.toml             Rust workspace manifest
├── mozhi.toml             Project configuration
├── mozhi.lock             Dependency lock file
├── README.md
├── LICENSE
└── CHANGELOG.md
```

## Technology Stack

| Component | Language | Purpose |
|-----------|----------|---------|
| Compiler | Rust | Lexer, parser, optimizer, codegen |
| Runtime | Rust | GC, threads, async, I/O, networking |
| Standard Library | Mozhi (.mz) | Pure Mozhi implementations |
| CLI Tools | Rust | Build, test, format, lint, debug |
| VS Code Extension | TypeScript | Syntax highlighting, LSP client |
| Neovim Plugin | Lua | Syntax highlighting |
| Zed Extension | Rust/JSON | Syntax highlighting |

## Building

```bash
# Build the entire workspace
cargo build --release

# Build specific component
cargo build -p mozhi-lexer
cargo build -p mozhi-parser
cargo build -p mozhi-gc

# Run tests
cargo test
```

## License

MIT
