# Runtime optimization test results

These are observed local results, not a claim of universal correctness or all
platforms passing. The sandbox is Linux x86_64, GCC 12, Rust 1.85.0, Python 3.11.
C binaries use `-O2`; the reference and VM use `rustc -O`. SQLite's installed
runtime library was linked using `-l:libsqlite3.so.0`; its development header was
extracted from the integrity-verified npm better-sqlite3 12.4.1 source archive.
OpenSSL development headers are unavailable, so these C builds have no native TLS.

## Passing checks

| Check | Observed result |
| --- | --- |
| Rust VM/native-build unit tests (`rustc --test mozhi-fast/src/main.rs`) | 6 passed, including 3 new frame-boundary tests |
| `tests/runtime_perf_test.py` | 9 passed; optional baseline differential comparison enabled |
| `tests/benchmark_runner_test.py` | 5 passed; median/verification/error/mismatch/timeout behavior |
| Package resolver Python suite | 23 passed |
| Native-build/config Python suite | 14 passed |
| Existing C unit files in `make test` | math, JSON, map, fs sandbox, shadow, hash, closure, shortcircuit, return-reference all passed |
| HTTP server integration | 29 passed |
| Hardening | 13 passed |
| Language features | 30 passed |
| Diagnostic codes/spans/JSON/output behavior | 32 passed |
| Mock AI diagnosis behavior | 21 passed |
| CLI alias behavior | 12 passed |
| Package lifecycle/compatibility (offline) | 78 passed |
| App lifecycle/compatibility (offline) | 22 passed |
| Hash/error/argv shell tests | 13 passed |
| Node NxMirror/native-package tests | 22 passed |
| npm package assembly Python tests | 4 passed |
| ASan + fatal UBSan, all 10 `tests/*.test.mz` unit files | All passed, including char/ord |
| New runtime regression suite using sanitized C binary | 9 passed |
| Three-language, all-workload 1,000-unit baseline smoke | All outputs matched (Rust, Python, C, VM) |
| 100,000-unit adaptive VM and scalar-constructor experiments | All completed outputs matched independent Rust/Python references |

Sanitizers were built with `-O1 -g -fsanitize=address,undefined
-fno-sanitize-recover=undefined -fno-omit-frame-pointer`. No new sanitizer finding
was observed. `ASAN_OPTIONS=detect_leaks=0` follows the existing repository's
policy for known retained pools/environments; this is **not** a leak-free claim.
Valgrind, Miri and a full ownership/GC audit were not performed.

## Full existing make test: not green

`make -C interpreter test` was invoked. It passed the resolver/native-build
suites, unit tests, integration, hardening and language-feature scripts, then
stopped at the HTTP client suite:

```
FAIL: https: native TLS + cert verification (live)
expected: true / 200
actual: false / 0
http_client: 12 passed, 1 failed, 0 skipped
```

The same HTTP client script was rerun against the **unchanged before binary**:
identical 12-pass/1-fail result. This is a baseline sandbox/no-TLS limitation,
not attributed to the performance patch and not silently changed to a pass.
The remaining scripts were then run separately, with the passing counts above.
Existing compiler warnings (including unrelated formatting/enum warnings) remain.

## Explicitly unverified / deferred

- Actual Linux ARM64, Windows and macOS execution was not available locally.
  A new CI matrix is provided; it has not been dispatched or observed passing.
- Live nxc/cloud publication, npm publishing, and release-binary-only lexer
  fixture tests require separate credentials/build artifacts/network. No release
  or registry write was attempted as part of this runtime work.
- Root compiler/runtime placeholder crates are not a working alternative runtime
  and are not counted as tested features. Standalone package-specific native lexer
  tests are outside the changed execution paths; their release workflow was not rerun.
- Very large benchmarks can exceed the recorded per-invocation timeout. Those
  rows are incomplete measurements, not passing tests or speed claims.
- Existing Rust VM numeric/module/closure semantic gaps are preserved and
  documented; passing differential tests are not proof of C/VM feature parity.

## Release recommendation

Do not merge on the claim that every test or every supported platform is green.
Review the known baseline TLS failure, run target CI (including a TLS-enabled
build), and inspect complete benchmark reports before any release. Nothing in
this work automatically merges or publishes the runtime.
