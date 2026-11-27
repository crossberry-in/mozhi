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
./target/release/mozhi-fast path/to/file.mz        # bytecode VM
./target/release/mozhi-fast --native file.mz       # native codegen (JIT)
```

The `--native` flag compiles the Mozhi program to C and runs it with a C
compiler (`CC`, default `gcc`), giving near-native execution speed for
compute-heavy programs.

## Native code generation (JIT)

`mozhi-fast --native` transpiles the AST to C and compiles it with gcc `-O2`.
For compute-heavy scalar programs (fibonacci, loops, math) this approaches C
speed:

| Benchmark | bytecode VM | native (--native) | speedup |
|-----------|-------------|-------------------|---------|
| `fib(30)` | 1562 ms | ~0.08 s (incl. gcc) | **~20×** |
| loop 10M  | 4269 ms | ~0.08 s (incl. gcc) | **~50×** |

> Note: the execution itself is microseconds; the ~80 ms is gcc compilation
> overhead. Native codegen currently supports scalar programs, functions,
> arithmetic, loops, `if`, string `echo`, and basic arrays. Complex features
> (functions returning arrays, `push`, string params) are not yet supported —
> use the bytecode VM for those.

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
| `src/vm.rs`         | Stack-based bytecode VM |
| `src/codegen.rs`    | Native code generator (AST → C, JIT via gcc) |
| `src/builtins.rs`   | Built-in functions (echo, len, push, math, ...) |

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

## Configured ahead-of-time release builds

`mozhi-fast build main.mz --target native -o dist/release/app --release`
uses the fail-closed scalar AOT compiler. `--debug` uses `-O0 -g`; release
uses `-O3`. Unsupported features (especially imports, collections, closures
and large exact integers) produce errors instead of silently disappearing.
`--target c` emits the same validated generated C. This is distinct from
the older experimental `--native` JIT path described above.

The C CLI integrates this with `[build] mode = "native"`, `output`, and
`release` in `mozhi.toml`. See [../docs/BUILD.md](../docs/BUILD.md) for
configuration, actual language limits, packaging, and performance caveats.
