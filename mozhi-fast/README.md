# Mozhi internal compiler and VM

This directory is part of **Mozhi**, not a separate language or public CLI.
Users run `mozhi` or its alias `mz`; project builds use `mozhi build` /
`mz build`. See [project builds](../docs/BUILD.md) and
[the single-CLI architecture](../docs/SINGLE_CLI.md).

## Embedded compiler

`src/embedded.rs` exposes a small C ABI for the native emitter. The default
interpreter Makefile links it into the public executable as a private static
library. Rust allocations stay internal, diagnostics are copied into
caller-owned buffers, and unwind-enabled builds catch Rust panics before
returning to C. No separate Mozhi compiler executable is launched.
A host C compiler is still required for AOT code generation.

The native emitter currently supports only numeric scalar functions, control
flow, math calls and literal printing. It does not provide full interpreter
parity or exact 64-bit integer semantics. Unsupported features fail rather
than being silently dropped. See the build documentation for limitations.

## Contributor-only VM tool

The standalone Cargo binary remains for VM development, benchmarks and
regression tests. It is **not** installed as an npm bin or required by users.
The directory and Cargo binary retain their historical names to avoid
breaking contributor automation.

```sh
cargo test --manifest-path mozhi-fast/Cargo.toml
cargo build --release --manifest-path mozhi-fast/Cargo.toml
# Internal VM regression checks, not a second language installation:
MOZHI_FAST_BIN="$PWD/mozhi-fast/target/release/mozhi-fast" \
  python3 tests/runtime_perf_test.py
```

Do not direct users to install this developer binary for project builds.
The public `mozhi` command intentionally ignores `MOZHI_FAST_BIN`; the
variable above configures only the contributor test/benchmark harness.

For measured results, methodology and current VM limitations, see
[runtime performance](../docs/RUNTIME_PERFORMANCE.md). Historical speed
claims for experimental backends are not release guarantees.
