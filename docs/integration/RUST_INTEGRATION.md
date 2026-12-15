# Rust Integration

Status: **implemented and tested** (Linux x86_64, Rust 1.100, edition 2021).

## 1. What it does

The `mozhi` crate (in-repository, not published to crates.io) wraps the C
ABI in a safe API: `Runtime::load_file`, `run()`, `Drop`-based teardown, and
typed errors. FFI safety rules — exactly-once free, no dangling buffers, no
borrowed C memory escaping a call — are enforced by construction.

## 2. Requirements

- cargo/rustc (edition 2021)
- The engine library: `cargo build -p mozhi-engine --release`
- A MZX package from `mz build`

## 3. Installation

Point a `path` dependency at the in-repository crate:

```toml
[dependencies]
mozhi = { path = "bindings/rust/mozhi" }
```

The crate's `build.rs` finds the engine at `<repo>/target/release`, or
honours `MOZHI_ENGINE_LIB_DIR`. It bakes the library directory into binaries
as an rpath; relocated installs can use `LD_LIBRARY_PATH` instead.

## 4. Project layout

```
my-app/
├── Cargo.toml      # mozhi = { path = "…" }
├── src/main.rs
└── app.mzx
```

## 5. Complete example (Example C)

`bindings/examples/rust-app/rust-app.rs`:

```rust
use std::error::Error;

fn main() -> Result<(), Box<dyn Error>> {
    let path = std::env::args().nth(1).expect("usage: rust-app app.mzx");

    println!("engine ABI: {}", mozhi::Runtime::abi_version());

    let runtime = mozhi::Runtime::load_file(&path)?;
    let result = runtime.run()?;
    println!("Mozhi said: {}", result.output());
    Ok(())
}
```

## 6. Build and run

```sh
cargo build -p mozhi-engine --release
cargo run --manifest-path bindings/examples/rust-app/Cargo.toml --release -- app.mzx
```

## 7. Expected output

```text
engine ABI: 1
Mozhi said: 42
```

## 8. API reference

| Symbol | Signature | Notes |
|---|---|---|
| `Runtime::abi_version()` | `→ u32` | linked engine ABI (1) |
| `Runtime::load_bytes(Vec<u8>)` | `→ Result<Runtime>` | 1 GiB cap enforced (3.16.1) |
| `Runtime::load_file(path)` | `→ Result<Runtime>` | reads exact bytes |
| `runtime.run()` | `→ Result<RunResult>` | fresh execution, default limits |
| `runtime.engine_abi()` | `u32` | ABI the handle was created with |
| `RunResult.output()` / `.output_bytes()` | `String` / `&[u8]` | captured stdout |
| `MozhiError { message }` | `Display` + `Error` | engine diagnostic text |

## 9. Ownership and FFI safety

- The raw handle lives only inside `Runtime`; `Drop` calls `mz_runtime_free`
  exactly once; `Send` is implemented because the engine permits concurrent
  `run` calls (freeing still requires quiescence, and `&self` borrows
  guarantee the handle outlives every `run`).
- Error strings are copied into owned `String`s inside the call; no C memory
  is borrowed across calls.
- Panics inside the engine are caught (`catch_unwind`) in the C ABI and
  surface as `ABI001` diagnostics, never unwinding into Rust hosts.

## 10. Error handling

```rust
match mozhi::Runtime::load_file("broken.mzx") {
    Err(e) => println!("load failed: {e}"),   // MZX001 / PKG001 / ABI001
    Ok(rt)  => { /* … */ }
}
```

## 11. Troubleshooting

- `libmozhi_engine.so: cannot open shared object file` — build the engine, or
  set `MOZHI_ENGINE_LIB_DIR` before building, or use `LD_LIBRARY_PATH`.
- Build warning about a missing library — the build.rs prints the exact path
  it expects; align it with your checkout layout.

## 12. Platforms

Tested on Linux x86_64 with stable Rust 1.100. The binding is plain `extern
"C"` and links dynamically; platforms follow the engine library's own
support (see `COMPATIBILITY_REPORT.md`).
