# Changelog

All notable changes to the Mozhi programming language will be documented in this file.

---

## [2.7.0] — 2026-08-08 — Library Support & Cloud Registry

### Added — pkgs-mz Cloud Registry Integration
- **Module resolver now checks pkgs-mz cloud first** before falling back to mozhi-doc registry
- User-published packages (from `mzpkg push`) are automatically available via `import`
- Supports both official packages and user packages (`author/package-name`)

### Added — 30+ New Built-in Functions
- **JSON**: `json_encode(value)`, `json_decode(string)` — full JSON serialization/deserialization
- **HTTP**: `http_get(url)`, `http_post(url, body)` — HTTP requests via curl
- **Process**: `run(command)`, `exec(command)`, `exit(code)` — shell commands and process control
- **Time**: `now()`, `timestamp()`, `sleep(seconds)` — time operations
- **String**: `split(s, sep)`, `join(arr, sep)`, `replace(s, from, to)`, `starts_with(s, prefix)`, `ends_with(s, suffix)`
- **Array**: `sort(arr)`, `reverse(arr)`, `contains(arr, val)`, `range(n)`, `format(template, args...)`
- **Functional**: `map`, `filter`, `reduce`, `zip`, `enumerate`, `keys`, `values`

### Added — Value JSON Support
- `Value::to_json()` — serialize any Mozhi value to JSON string
- `Value::from_json(string)` — parse JSON string into Mozhi value
- Supports nested objects, arrays, strings, numbers, booleans, null

### Optimized — Library Resolution
- Faster package lookup with cloud API priority
- Auto-install from pkgs-mz.cloud when package not found locally
- Better error messages with installation hints

### Fixed
- Module resolution now correctly handles `author/package` format
- Library auto-install works with both registries
- Better handling of missing packages with helpful error messages

---

## [2.5.0] — 2026-08-03 — C Interpreter upgrades

### Added — array / matrix programming
- **Array element assignment**: `a[i] = v` and nested `m[i][j] = v` now mutate
  arrays in place (previously errored with "Invalid assignment target").
- **Compound element assignment**: `a[i] += v`, `a[i] *= v`, etc.
- Functions can now **return arrays and matrices** safely (fixed a use-after-free
  that crashed when a function returned a local array, e.g. built with `push`).
- `push`/`pop` inside functions work reliably (no more double-free crash).

### Added — literals
- **Trailing commas** in array literals: `[1, 2, 3,]`.
- **Multi-line array / matrix literals** with trailing commas:
  ```
  M = [
      [1.0, 2.0,],
      [3.0, 4.0,],
  ]
  ```

### Fixed — scoping
- Assignment inside a function is now **local to that function**: a function's
  `i = 0` no longer overwrites a same-named variable in the caller's scope.
  Blocks (`if`/`while`/`for`) still update the enclosing scope as documented.

### Added — math builtins
- `min(a, b)`, `max(a, b)`, `round(x)`, `clamp(x, lo, hi)`.

### Standard library
- `std/math`: added NN helpers `sigmoid`, `tanh`, `relu`, `lerp`, `clamp_value`,
  `log2`, `log10` (built on the native `exp`/`log`/`pow`/`clamp` builtins).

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
