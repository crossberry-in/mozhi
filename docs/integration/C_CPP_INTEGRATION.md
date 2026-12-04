# C and C++ Integration

Status: **implemented and tested** (Linux x86_64, engine ABI 1). The C layer
is the foundation every other binding uses.

## 1. What it does

A C or C++ application loads a verified Mozhi MZX package into an embedded
runtime, executes it, and receives everything the program printed. The host
controls the whole lifecycle: create, run (any number of times), destroy.

The public surface is intentionally small — four functions, one opaque
handle. It maps 1:1 onto `runtime/engine/src/ffi.rs`; nothing is simulated.

| C symbol | Purpose |
|---|---|
| `mz_runtime_abi_version()` | runtime ABI implemented by the library (1) |
| `mz_runtime_new(data,len,error,cap)` | decode a package, create a runtime |
| `mz_runtime_run(rt,out,cap,required,error,cap)` | execute entrypoint, capture stdout |
| `mz_runtime_free(rt)` | destroy the runtime exactly once |

Return codes of `mz_runtime_run`: `0` success, `1` error (diagnostic in
`error`), `2` stdout buffer too small (`required` reports the size; the
execution already happened and a re-run is a fresh execution).

## 2. Requirements

- A C11 compiler (`cc`) and, for C++, a C++17 compiler (`g++`)
- The engine library: `cargo build -p mozhi-engine --release`
- A MZX package: the Mozhi CLI (`mz build --format mzx`)
- `mozhi.h` / `mozhi.hpp` from `bindings/include/`

## 3. Project layout

```
my-host/
├── mozhi.h        (copy from bindings/include/)
├── main.c         (or main.cpp)
└── app.mzx        (built once with mz build)
```

## 4. Complete C source

See `bindings/examples/c-package-runner/c-package-runner.c` for the full
tested program. The essential flow:

```c
#include "mozhi.h"

uint32_t abi = mz_runtime_abi_version();          /* expect 1 */
char error[256] = {0};
mz_runtime *rt = mz_runtime_new(data, len, error, sizeof error);
if (!rt) { /* error holds e.g. "MZX001: unsupported header/version/ABI/features" */ }

size_t required = 0;
int rc = mz_runtime_run(rt, NULL, 0, &required, error, sizeof error);
if (rc == 2 && required > 0) {                    /* size, then capture */
    uint8_t *out = malloc(required);
    rc = mz_runtime_run(rt, out, required, NULL, error, sizeof error);
    /* output is out[0..required) — the program's stdout */
}
mz_runtime_free(rt);
mz_runtime_free(NULL);                            /* NULL is a documented no-op */
```

## 5. Complete C++ source

The C++ wrapper (`bindings/include/mozhi.hpp`) adds RAII ownership, move
semantics, two-step stdout sizing, and error transport without exceptions:

```cpp
#include "mozhi.hpp"

mozhi::Runtime runtime;
auto result = runtime.execute_file("app.mzx");
if (!result.ok()) {
    std::cerr << result.error() << '\n';
    return 1;
}
std::cout << result.output();
```

`runtime.run()` re-executes the loaded package; `load_bytes()` accepts
in-memory packages. Attempting to feed `.mz` source text fails at load with
the engine's `MZX001` diagnostic — compilation belongs to the CLI.

## 6. Build and run

```sh
cargo build -p mozhi-engine --release                     # once
cc  -std=c11   -O2 -I bindings/include \
    bindings/examples/c-package-runner/c-package-runner.c \
    -L target/release -Wl,-rpath,"$PWD/target/release" \
    -lmozhi_engine -o c-runner
g++ -std=c++17 -O2 -I bindings/include \
    bindings/examples/cpp-app/cpp-app.cpp \
    -L target/release -Wl,-rpath,"$PWD/target/release" \
    -lmozhi_engine -o cpp-app

mz build hello.mz --format mzx --mode portable -o hello.mzx
./c-runner hello.mzx
./cpp-app  hello.mzx
```

## 7. Expected output

```text
engine ABI: 1
package loaded
program output (17 bytes):
hello from Mozhi
runtime released
```

```text
engine ABI: 1
Mozhi said: 42
```

## 8. Error handling

| Diagnostic | Meaning | Host action |
|---|---|---|
| `ABI001: invalid input pointer/size` | NULL data or len > 16 MiB | fix the buffer |
| `MZX001: invalid file size` | shorter than a package header | ship a real .mzx |
| `MZX001: unsupported header/version/ABI/features` | foreign/broken artifact | rebuild with `mz build` |
| `PKG001: package SHA256 mismatch` | tampered bytes | reject the file |
| `RT002: execution limits outside hard bounds` | engine misuse | report upstream |
| run rc = 2 | stdout larger than buffer | allocate `required`, re-run |

## 9. Memory ownership

- `mz_runtime_new` returns an owned handle; `mz_runtime_free` it once.
- Buffers (`out`, `error`) are caller-allocated and write-only; the library
  keeps no pointer into them after a call returns.
- The handle must not be used after free; freeing while another thread runs
  the same handle is forbidden (concurrent `run` calls are otherwise fine).

## 10. Troubleshooting

- `cannot find -lmozhi_engine` — build the engine or point `-L` at
  `target/release`; at runtime use `-Wl,-rpath` or `LD_LIBRARY_PATH`.
- `undefined symbol` in C++ — include `mozhi.hpp` (which wraps the header in
  `extern "C"`), not the raw declarations.
- Program output truncated — you ignored rc = 2; re-run with the required size.

## 11. Performance notes

`Engine::new` compiles functions lazily on first call; the first `run`
includes compilation, later runs are near machine-speed. Fuel is bounded at
10,000,000 blocks and stdout at 1 MiB per run by default limits.

## 12. Platforms

Tested on Linux x86_64 (Debian 13, glibc 2.34+). The engine crate builds as
`cdylib`/`staticlib` on any platform the toolchain supports; ARM64 results
are listed in `COMPATIBILITY_REPORT.md` only where actually tested.
