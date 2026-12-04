# Mozhi Bindings

Cross-language integration layer for the Mozhi native runtime. See
`docs/integration/README.md` for the full guide and
`docs/integration/COMPATIBILITY_REPORT.md` for the tested platform matrix.

| Path | What it is |
|---|---|
| `include/mozhi.h` | the stable C ABI contract (engine ABI 1) |
| `include/mozhi.hpp` | C++17 RAII wrapper over the C API |
| `python/mozhi/` | Python ctypes binding (stdlib only) |
| `rust/mozhi/` | safe Rust binding crate (path dependency) |
| `nodejs/mozhi.js` | Node.js binding over koffi (module is local, npm package not published) |
| `examples/` | complete runnable projects: C runner, C++ app, Python app, Rust app, Node.js app, native-module interpreter demo, portable MZX flow |
| `tests/run-integration.sh` | automated suite: 25 checks across all layers |

Quick start (repository root):

```sh
cargo build -p mozhi-engine --release     # engine shared library
bindings/tests/run-integration.sh         # 25 passed, 0 failed
```

The public API is intentionally small — `mz_runtime_abi_version`,
`mz_runtime_new`, `mz_runtime_run`, `mz_runtime_free` — and every binding is
a direct mapping of `mozhi.h`. Features that do not exist (per-function
calls, host-registered native functions, scalar entrypoint returns) are
documented as planned, not simulated.
