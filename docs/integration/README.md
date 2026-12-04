# Mozhi Cross-Language Integration

Status: **implemented and tested on Linux x86_64** (Mozhi 3.12.0, engine ABI 1).
Everything documented here runs in the repository via
`bindings/tests/run-integration.sh` (25 checks, all green). Features that are
not implemented are labelled **Planned** and are never presented as working.

## What this is

A layered system that lets applications written in other languages execute
Mozhi packages through one stable C ABI, without changing Mozhi's identity,
CLI behaviour, or website branding.

```
┌──────────────────────────────────────────────┐
│  Layer 7  External applications (C, C++,     │
│           Python, Rust, Node.js, …)          │
├──────────────────────────────────────────────┤
│  Layer 6  Language bindings                  │
│           mozhi.h / mozhi.hpp / ctypes /     │
│           mozhi crate / koffi module         │
├──────────────────────────────────────────────┤
│  Layer 5  Stable C ABI  (libmozhi_engine.so) │
│           mz_runtime_abi_version / _new /    │
│           _run / _free                       │
├──────────────────────────────────────────────┤
│  Layer 4  Runtime library (runtime/engine)   │
│           limits, fuel, stdout capture       │
├──────────────────────────────────────────────┤
│  Layer 3  Native backend (lazy JIT)          │
├──────────────────────────────────────────────┤
│  Layer 2  MIR 1.0 scalar intermediate rep.   │
├──────────────────────────────────────────────┤
│  Layer 1  Mozhi compiler + CLI (mz)          │
│           lexer/parser/optimizer, MZX 2.0    │
└──────────────────────────────────────────────┘
```

The contract between layers 5 and 6 is `bindings/include/mozhi.h`. Every
binding is a thin, direct mapping of that header — no binding invents
additional semantics.

## Capability matrix (tested facts)

| Capability | 3.12.0 native CLI | C ABI (libmozhi_engine) | 3.10 interpreter |
|---|---|---|---|
| Execute `.mz` source | yes (`mz run`) | no (packages only) | yes |
| Compile to MZX 2.0 | yes (`mz build --format mzx`) | no | no |
| Verify/inspect package | yes (`verify`, `inspect`) | header+ABI+SHA256 at load | no |
| Execute MZX package | yes | yes | no |
| Capture program stdout | terminal | `out`/`required` buffers | terminal |
| Error diagnostics | exit code + message | `error` buffer, codes ABI001/MZX001/PKG001/RT002 | messages |
| Entrypoint scalar return | no (always 0) | not exposed | no |
| Module imports (`import x`) | **no** — SRC001 | not applicable | yes (builtins + local files) |
| Native builtin modules | no | not applicable | yes (math/json/fs/db/web/http/hash/template) |
| Host-registered native functions | **Planned** | **Planned** | **Planned** |
| Per-function calls with arguments | **Planned** | **Planned** | in-language only |

See `COMPATIBILITY_REPORT.md` for platform test results.

## Files

| Path | Purpose |
|---|---|
| `bindings/include/mozhi.h` | the stable C ABI contract |
| `bindings/include/mozhi.hpp` | C++17 RAII wrapper |
| `bindings/python/mozhi/__init__.py` | Python ctypes binding |
| `bindings/rust/mozhi/` | Rust safe binding crate |
| `bindings/nodejs/mozhi.js` | Node.js koffi binding |
| `bindings/examples/…` | complete runnable projects A–F |
| `bindings/tests/run-integration.sh` | the automated test suite |
| `C_CPP_INTEGRATION.md` | C and C++ guide |
| `PYTHON_INTEGRATION.md` | Python guide |
| `RUST_INTEGRATION.md` | Rust guide |
| `NODEJS_INTEGRATION.md` | Node.js guide |
| `NATIVE_MODULES_AND_IMPORTS.md` | imports + native modules guide |
| `MZX_INTEROP.md` | package interoperability guide |
| `COMPATIBILITY_REPORT.md` | platform and test matrix |

## One-time setup

```sh
# 1. Mozhi CLI (also the installer used by the official website)
curl -fsSL https://cbmozhi.netlify.app/install.sh | sh

# 2. Engine shared library from repository source
cargo build -p mozhi-engine --release     # -> target/release/libmozhi_engine.so

# 3. Run the whole integration suite
bindings/tests/run-integration.sh
```

The suite reports `integration summary: 25 passed, 0 failed` on a healthy
setup; any FAIL line names the layer to investigate.
