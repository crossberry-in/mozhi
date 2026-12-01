# Testing in Mozhi

## Native stdin phase tests

After building the native runtime, run `python3 -B tests/native311_stdin_test.py`.
The runner tests direct stdin, actual shell heredocs/custom delimiters/pipelines,
redirection, limits, read/UTF-8/syntax/runtime errors, JSON diagnostics, check and
MZX/standalone build round trips. Python and bash drive the tests only; native
execution also passes with `PATH` empty. Scope and exact results are recorded in
[NATIVE_311_SCRIPTING_REPORT.md](NATIVE_311_SCRIPTING_REPORT.md).


## Native 3.11 documentation examples

The experimental native CLI has no `mz test`/assertion-library command. The
3.10 test-runner instructions below are not native 3.11 APIs. For native programs:

```sh
mz check h.mz
mz run h.mz
mz build h.mz
mz verify h.mzx
mz run h.mzx
mz build h.mz --standalone -o h
./h
```

MZX is not directly executable. The [native language](native311/language.md),
[variables](native311/variables.md), [functions](native311/functions.md) and
[examples](native311/examples.md) include expected output. Contributor checks:

```sh
cargo build --offline --locked --release -p mozhi -p mozhi-engine
python3 -B tests/native311_docs_test.py
python3 -B tests/native311_standalone_test.py
```

Docs tests compare bundled help with Markdown, then run every paired
`mozhi`/expected-output block under O0/O1 as source and MZX. Rebuild after Markdown
changes because help text is embedded, not loaded from the working directory.

## 3.10 language test runner


These instructions target Mozhi 3.10.0. `mz` and `mozhi` are equivalent
commands; language tests remain interpreted regardless of project build mode.

## Native assertions

Assertions are built into the language — no import needed. On failure
they abort the running script with a runtime error; `mozhi test` reports
the file as FAILED.

```mozhi
assert(cond[, message])
assert_eq(actual, expected[, message])
assert_ne(a, b[, message])
assert_null(value[, message])
```

`assert_eq` compares ints, floats (cross-type numeric equality), strings,
booleans and null; failure messages include both values.

## Writing tests

Test files end with `.test.mz`. Put them in `tests/`:

```mozhi
# tests/math.test.mz
import math
assert_eq(math.sqrt(16), 4, "sqrt")
assert_eq(math.round(3.14159, 2), 3.14, "round")
```

## Running

```bash
mozhi test              # runs every tests/*.test.mz
mozhi test tests/math.test.mz   # one file
```

Output:

```
Running 4 test file(s) from tests
  tests/fs_sandbox.test.mz                 PASS
  tests/json.test.mz                       PASS
  tests/map.test.mz                        PASS
  tests/math.test.mz                       PASS

4 passed, 0 failed
```

Exit code is 0 when everything passes, 1 otherwise — suitable for CI.

## HTTP integration tests

`tests/integration_test.sh` starts the example app on a scratch port and
exercises routing, JSON APIs, template escaping, SQL-injection resistance,
static-file traversal guards, 404/413 handling, and security headers with
curl. Run it from the repo root:

```bash
bash tests/integration_test.sh
```

## Test guidance

- Each test file runs in a fresh process, in sorted filename order.
- The fs module's sandbox root is the process working directory; tests that
  write files should clean up with `fs.remove`.
- Paths that escape the sandbox raise runtime errors by design — cover them
  in shell-level integration tests where a nonzero exit is the assertion.

## Contributor build and regression checks

Running `.test.mz` files through the installed CLI does not require Rust or a
C/C++ compiler. Building the interpreter from source does: install C++17 and C/SQLite development
files, a Rust toolchain, Python 3 and Node.js 22+ before running these commands
from the repository root.

```sh
make -C interpreter
python3 tests/unified_build_test.py
python3 tests/native_build_test.py
python3 tests/pkg_resolve_test.py
python3 tests/npm_package_test.py
node --test tests/nxmirror.test.js tests/native_package.test.js
cargo test --manifest-path mozhi-fast/Cargo.toml
python3 tests/runtime_perf_test.py
python3 tests/benchmark_runner_test.py
```

The unified-build tests verify both public command aliases, independence from
an external Mozhi compiler, TOML mode selection, standalone executables,
output-path validation and preservation of a previous executable on failure.
Native tests need a working host `cc` (or an executable path in `CC`).
The standalone Cargo VM is contributor tooling only; `MOZHI_FAST_BIN` can
select it for runtime/benchmark tests but is ignored by the public CLI.

Run the broader unit/integration suite with:

```sh
make -C interpreter test
```

Some HTTP/AI tests depend on live network services or TLS support. The npm
Linux executables do not bundle OpenSSL; native-module HTTPS is unavailable
in those builds. The previously observed full-suite HTTPS failure must not
be treated as a green run. See [performance validation](RUNTIME_PERFORMANCE.md)
and the [3.10.0 publication record](releases/3.10.0.md) for the actual scope
and known caveats. Benchmark methodology is documented in the
[benchmark guide](../benchmarks/README.md); the large matrix remains partial.

### Sanitizer checks

```sh
make -C interpreter debug
ASAN_OPTIONS=detect_leaks=0 python3 tests/unified_build_test.py
ASAN_OPTIONS=detect_leaks=0 python3 tests/native_build_test.py
```

The C debug target enables AddressSanitizer and fatal UndefinedBehaviorSanitizer.
Rust code is not sanitizer-instrumented by this target. Leak checks are disabled
because of pre-existing exit-time retention; passing these checks does not
prove leak freedom. Clean before switching back to a release configuration.

### C++ interpreter migration checks

```sh
make -C interpreter CXX=g++
python3 -B tests/cpp_migration_test.py
MOZHI_TEST_OFFLINE=1 bash tests/http_client_test.sh
```

The migration suite checks C/C++ header layouts and C linkage, plus successful
local HTTPS, untrusted-certificate refusal and hostname-mismatch refusal. It
requires an OpenSSL-enabled interpreter and the `openssl` CLI. The offline flag
skips only the external live HTTPS probe, visibly; all loopback checks still run.
Use `CXX=clang++ CC=clang` for a separate clean compiler build. See
[CPP_MIGRATION.md](CPP_MIGRATION.md) for scope and actual local results.
