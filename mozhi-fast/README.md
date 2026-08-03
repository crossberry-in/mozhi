# mozhi-fast — Mozhi bytecode VM in Rust

A fast bytecode-VM implementation of the Mozhi interpreter, written in Rust.
The C interpreter (`interpreter/`) is a tree-walking interpreter; this Rust
VM compiles Mozhi source to bytecode and executes it on a stack-based VM, which
is faster and safer.

## Build

```bash
cd mozhi-fast
cargo build --release
# binary at target/release/mozhi-fast
```

## Run

```bash
./target/release/mozhi-fast path/to/file.mz
```

## Architecture

| File | Role |
|------|------|
| `src/token.rs` | Token types |
| `src/lexer.rs` | Lexer (source → tokens) |
| `src/ast.rs` | Abstract syntax tree |
| `src/parser.rs` | Pratt parser (tokens → AST) |
| `src/opcode.rs` | Bytecode opcodes + chunk (constant pool) |
| `src/compiler.rs` | AST → bytecode chunks (one chunk per function) |
| `src/value.rs` | Runtime values (int, float, string, array, map, closure) |
| `src/vm.rs` | Stack-based bytecode VM |
| `src/builtins.rs` | Built-in functions (echo, len, push, math, ...) |

## Supported

- Variables & assignment (incl. `a[i] = v`, `m[i][j] = v`, compound `a[i] += v`)
- Functions, recursion, closures
- Arrays (reference semantics via `Rc<RefCell>`), maps, for-in
- Control flow: `if`/`else`, `while`, c-style `for`, `match` (value arms)
- String/array methods: `len`, `upper`, `split`, `join`, `push`, ...
- Math builtins: `exp`, `log`, `pow`, `sqrt`, `min`, `max`, `round`, `clamp`, ...
- Multi-line / trailing-comma array literals

## Benchmark

On `fib(30)` and tight `while` loops the Rust bytecode VM is faster than the C
tree-walking interpreter and avoids C's 32-bit int overflow (correct 64-bit
arithmetic).

## Notes

- `match` arms using `=> return X` (as in the `enums` example) are not yet
  supported; value arms (`0 => "a"`) work.
- `enum`/`struct` declarations are skipped (parsed as no-ops) like the C
  interpreter's current behavior.
