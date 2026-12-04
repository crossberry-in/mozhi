# Integration Compatibility Report

Generated: 2026-12-04, repository revision with integration work applied
(Mozhi 3.12.0, engine ABI 1). Every claim below reflects an actual test run
in this environment; untested rows say **not tested**.

## Environment

| Item | Value |
|---|---|
| Host | Linux x86_64, Debian GNU/Linux 13 (trixie) |
| Kernel libc | glibc 2.34+ required by the runtime |
| Rust | stable 1.100.1 (engine + binding builds) |
| C/C++ | gcc/g++ 14 (Debian) |
| Python | CPython 3.12.16 (uv distribution) |
| Node.js | v24.22.3, koffi 3.4.0 |
| Mozhi CLI | 3.12.0 experimental native (released installer) |
| Interpreter | 3.10.0 built from source (`make MOZHI_NATIVE=0`) |

## Test matrix — `bindings/tests/run-integration.sh`

25 checks, all passing:

| # | Layer | Checks | Result |
|---|---|---|---|
| 1 | engine unit tests (`cargo test -p mozhi-engine`) | null-safety of every FFI entry | PASS (4/4) |
| 2 | engine shared library | cdylib build, 4 exported symbols | PASS |
| 3 | MZX fixtures | build ×3, verify, inspect integrity line | PASS |
| 4 | C host API | compile, ABI probe, stdout capture, teardown, garbage rejection, tampered rejection | PASS (6) |
| 5 | C++ RAII wrapper | compile, `execute_file` output | PASS (2) |
| 6 | Python ctypes | ABI probe, run, `MozhiError` diagnostic | PASS (3) |
| 7 | Rust binding | run, error diagnostic | PASS (2) |
| 8 | Node.js koffi | run, error diagnostic | PASS (2) |
| 9 | native modules | interpreter imports (math+json+local), native CLI rejects imports (SRC001) | PASS (2) |
| 10 | portable MZX | verify + ABI agreement, external host execution | PASS (2) |

## Scenario tests (executed during development)

| Scenario | Command | Observed |
|---|---|---|
| Runtime init from CLI package | `mz_runtime_new(hello.mzx)` | handle, empty error buffer |
| Runtime init from garbage | 13-byte file | `MZX001: invalid file size` |
| Runtime init from tampered package | header-valid, byte flipped | `PKG001: package SHA256 mismatch` |
| Execution | `mz_runtime_run` | rc 0, output `hello from Mozhi\n` (17 B) |
| Output sizing | first run with cap 0 | rc 2, `required` = 17 |
| Shutdown | `mz_runtime_free` + `free(NULL)` | clean, no output |
| Entrypoint scalar value | `fn main() { return 21 * 2 }` via engine | value not propagated (synthetic `__entry`); stdout is the result channel |
| Import rejection (native) | `mz run imp.mz` with `import math` | `SRC001 at byte 21: unsupported character/token` |
| Interpreter imports | `interpreter/build/mozhi run stats.mz` | `1200` |
| ABI agreement | `mz inspect` vs `mz_runtime_abi_version()` | both report ABI 1 |

## Platform compatibility

| Platform | Engine build | CLI install | Integration suite |
|---|---|---|---|
| Linux x86_64 (Debian 13) | tested | tested | tested (25/25) |
| Linux aarch64 | not tested in this environment | tested (user report: Ubuntu 24.04, installer completed, `mz --version` OK) | not tested |
| Android/Termux | not tested | not tested | not tested |
| Windows / macOS | not tested | not tested | not tested |

The released CLI installer is arch-pinned (linux-x86_64, linux-aarch64
binaries in the 3.12.0 release metadata); other platforms have no published
runtime, so integration there is unverified. The engine crate builds as a
plain cdylib wherever Rust runs, but this claim is not backed by a test run
on those platforms.

## Known limitations (by design, not bugs)

- No per-function invocation from hosts; no argument passing; no scalar
  entrypoint return. The engine executes the package entrypoint and captures
  stdout.
- No host-side native function registration in any toolchain.
- Module imports exist only in the 3.10 interpreter; the native scalar CLI
  rejects them (SRC001).
- Packages are unsigned; the SHA256 seal detects corruption, not malicious
  rebuilds.

## Reproducing

```sh
cargo build -p mozhi-engine --release
bindings/tests/run-integration.sh          # 25 passed, 0 failed
```

Individual layers can be skipped for focused runs:
`SKIP_NODE=1`, `SKIP_INTERPRETER=1`, `MZ=/path/to/mz`.
