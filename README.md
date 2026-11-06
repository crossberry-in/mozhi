# Mozhi Programming Language

<div align="center">

**A full-stack programming language with a native web platform.**

Interpreter in C (+ Rust bytecode VM). Standard library in Mozhi.

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Version: 3.0.0](https://img.shields.io/badge/Version-3.0.0-green.svg)](CHANGELOG.md)
[![Language: C](https://img.shields.io/badge/Runtime-C-blue.svg)]

</div>

---

## Native Full-Stack Development (v3.0)

Mozhi ships a complete server-side web platform inside the interpreter —
no PHP, Python, Node.js, or external language bridges:

```mozhi
import web
import json
import math
import db
import fs

let app = web.create()

app.get("/", fn(req, res) {
    return res.render("index.html", { title: "Mozhi", notes: app_notes() })
})

app.get("/api/health", fn(req, res) {
    return res.json({ status: "ok", language: "Mozhi" })
})

app.post("/api/calculate", fn(req, res) {
    let data = req.json()
    return res.json({ result: math.pow(data.a, data.b) })
})

app.listen("127.0.0.1", 8080)
```

- **HTTP server** — routing with `:params`/wildcards, middleware, static
  files, cookies, custom 404/500, graceful shutdown, request limits
- **HTML templates** — auto-escaping, loops, conditions, layouts
  (`{% extends %}`), filters, caching; safe expression language
- **JSON** — strict parser/serializer with validation
- **math** — 30+ functions with defined numeric error policy
- **fs** — sandboxed filesystem (traversal + symlink protected)
- **db** — SQLite with prepared statements, transactions, migrations

See **docs/WEB_GUIDE.md** for the full guide, **examples/mozhi-web/** for a
working app, and **docs/CLI.md** for `mozhi new / dev / serve / test / fmt /
lint / build`.

## Apps — .mz → .pkg → launcher → full window (v3.8)

Mozhi apps use the same shape as Android's architecture, with Mozhi's own
parts: write app code in **`.mz`**, build a **`.pkg`** release, **install**
it — the launcher shows the app's **logo and name**, and clicking it opens
the app in a **full window**.

| Android | Mozhi |
| --- | --- |
| Kotlin (`.kt`) | `.mz` |
| `AndroidManifest.xml` | `[app]` section in `mozhi.toml` |
| Gradle → APK | `mz app build` → `<name>-<version>.pkg` |
| `adb install` | `mz app install` |
| launcher icon + label | `mz app home` (tiles with monogram + name) |
| tap icon → full-screen Activity | `mz app open` → full app window |

```sh
mz app new counter --id in.crossberry.counter --label Counter
mz app build counter                            # → dist/counter-0.1.0.pkg
mz app install counter/dist/counter-0.1.0.pkg   # → ~/.mozhi/apps/<id>/
mz app open in.crossberry.counter               # full app window
mz app home                                     # launcher home screen
```

A working example lives in **examples/counter-app/** (tap counter with its
own logo). Full guide, `.pkg` format and honest scope: **docs/APPS.md**.

> Scope note: the `.pkg` is Mozhi's app package (a zip with manifest,
> sources and SHA-256 manifest) — not an Android APK, and it does not
> install on Android. Today the full window is the app's own web UI opened
> in a browser window; the same `.pkg` is what the NoxOS v0.4 device
> launcher is planned to install natively.

## Building the interpreter

```bash
make -C interpreter        # -> interpreter/build/mozhi
make -C interpreter test   # unit tests + HTTP integration test
```

Requires: a C compiler, `libsqlite3-dev`, pthreads.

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
