# Interpreter C → C++17 source migration

## Scope and status

All **21 project-owned interpreter implementation translation units** under
`interpreter/src/` and `interpreter/src/modules/` have migrated from `.c` to
`.cpp` and compile as C++17. This is a working language-mode migration with
compatibility fixes, **not an object-oriented rewrite** or a new Mozhi runtime.
Existing parsing, evaluation, module behavior and memory ownership are retained.

Some C intentionally remains, as requested:

- Six vendored RFC 6234 SHA/HMAC/HKDF sources remain unmodified C, compiled by
  `CC`. The adapter calls them through `extern "C"`.
- SQLite amalgamation, when supplied by release tooling, remains C; local
  development can link the system SQLite library.
- Public C-callable interpreter headers and Rust's C ABI remain available.
- The older native-build pipeline still generates C for a host C compiler.
  Changing the implementation language does not change its output contract.
- Historical `.c` benchmark result fixtures remain unchanged for reproducibility.

The Rust compiler/JIT, optimizer, 3.12 package implementation, and language syntax
are unchanged. The migrated full-language interpreter retains its existing
**3.10.0** version; the separate Rust native scalar CLI reports **3.12.0**.
No publication or version relabeling is implied by a source-language migration.

## Implementation changes

- `interpreter/Makefile` now discovers owned `.cpp` sources and vendor `.c`
  sources separately, compiles with `CXX` and `CC` respectively, and links using
  `CXX`. Default C++ language mode is `-std=c++17`. Existing CFLAGS optimization,
  warning and sanitizer settings are shared by both languages, while CXXFLAGS
  adds C++-specific settings. POSIX feature macros are kept in CPPFLAGS so
  overriding CFLAGS cannot accidentally drop required declarations.
- Allocation results have explicit typed `static_cast` conversions without
  changing allocator/free pairing or ownership. No `-fpermissive` is used.
- C `_Thread_local` pools now use C++ `thread_local`.
- `Object.as.class` is renamed to `Object.as.class_data` because `class` is a
  C++ keyword. Layout is unchanged, but **C source accessing that internal field
  must use the new spelling**. This is not a claim of total C-source compatibility.
- Object-pool next-pointer storage uses `memcpy`, replacing type-punned pointer
  dereferences that violate strict aliasing. Boolean singleton initialization
  and poll descriptors use C++17-compatible initialization rather than C
  designated-initializer extensions.
- Internal HTTP/SQLite dispatch-table forward declarations use anonymous
  namespace declarations/definitions instead of C tentative definitions.
- AI HTTP cleanup scopes avoid jumping over initialized C++ locals. HTTP query
  parsing uses const-correct string pointers. Rust compiler entry points are
  explicitly declared with C linkage.
- Project interpreter headers have C++ linkage guards. The new C-client test
  includes every interpreter header, calls the C++ resolver using its C symbol,
  and checks representative type sizes/offsets against a C++ client.

## Build and test

With a normal development installation (GCC/G++ or Clang, make, Rust, SQLite
headers/library; optional OpenSSL headers/library):

```sh
make -C interpreter CXX=g++ CC=gcc
make -C interpreter test
# TLS-enabled build and openssl command required for the local TLS checks:
python3 -B tests/cpp_migration_test.py

# For a separate source-only configuration without Rust's embedded compiler:
make -C interpreter MOZHI_NATIVE=0 BUILD_DIR=build/cpp-source-only

# Sanitizers (clean/rebuild using a separate output directory):
make -C interpreter debug BUILD_DIR=build/cpp-debug
ASAN_OPTIONS=detect_leaks=0 interpreter/build/cpp-debug/mozhi tests/hash.test.mz
```

Installed users do not need C++ development tools. The older CLI's generated
native programs still require a host C compiler **at build time**, not at run
time. Dynamic library requirements depend on the actual target/toolchain; this
migration does not certify static linking or full standalone dependency closure.
The local release binary did not acquire a `libstdc++` DT_NEEDED dependency;
that observation is not a guarantee for other compilers or platforms.

For an offline test environment:

```sh
MOZHI_TEST_OFFLINE=1 make -C interpreter test
```

This explicitly skips only the public external HTTPS probe and reports it as a
skip, not a pass. Loopback HTTP and TLS validation still run normally (the latter
via `tests/cpp_migration_test.py`). Without this flag, live HTTPS assertions are
unchanged. Do not disable certificate validation to make an offline test pass.

## Build consumers and CI

The interpreter release and npm workflows now use the shared Makefile with
`zig c++`/`zig cc` instead of stale `.c` globs or compiling all sources as C++.
Vendor SQLite stays C. Release compilation errors are no longer swallowed by
`|| true` or a successful-looking partial-build fallback. This does not fix or
certify pre-existing platform portability gaps in those release targets.

`scripts/build-and-release.sh` also delegates interpreter compilation to make.
The resolver ctypes test compiles the migrated implementation with `CXX` and
still resolves unmangled C symbols. The paired optimization benchmark builder
uses `object.cpp` and accepts `--cxx`. It rejects an old C-only baseline instead
of silently mixing it into a C++ build; reproduce old measurements with the
historical script/revision. Historical result files were not rewritten.

Interpreter CI now describes a GCC/G++ and Clang/Clang++ native matrix on x86_64
and ARM64, with strict C++17 syntax and local TLS/ABI tests. The native-integer
workflow selects the matching C++ driver for its C compiler. These workflow
changes were YAML/shell-syntax checked locally, **not dispatched or executed**.
No Windows/macOS/cross-platform success claim follows from editing workflows.

## Actual local validation

Host: **Linux x86_64**, **GCC/G++ 12**. Full build uses the embedded Rust compiler
built with the existing developer Rust 1.100.1 toolchain, system SQLite/OpenSSL
shared libraries, and development headers under ignored build output. No new
third-party source/toolchain was committed. Strict checks use
`-std=c++17 -pedantic-errors -Werror=write-strings`; no permissive conversions.

| Check | Result |
| --- | --- |
| Strict C++17 syntax, all 21 owned sources, SQLite + TLS enabled | Passed |
| Native-enabled full interpreter build, SQLite + TLS | Passed |
| Fresh source-only build, DB and TLS disabled | Passed; hash suite also passed |
| Full `make -C interpreter test` with explicit offline flag | Passed; external HTTPS probe and optional absent mozhi-doc checkout checks skipped |
| Language suites: math/json/map/fs sandbox/shadow/hash/closure/short-circuit/retref | 9 suites passed |
| Those same suite stdout/exit values versus retained pre-migration C binary | 9/9 matched |
| Embedded compiler/unified CLI tests | 6 passed |
| Native build/package lifecycle tests | 15 passed |
| Package resolver C ABI/import tests | 23 passed, none skipped with the built interpreter |
| Native integer/codegen regression tests | 9 passed |
| Web HTTP integration | 29 passed |
| Security hardening | 13 passed |
| Language features | 30 passed |
| HTTP client | 12 passed, 1 explicit external-network skip |
| Diagnostics | 32 passed |
| AI local mock/opt-in behavior | 21 passed |
| mz alias | 12 passed |
| npm package commands/import resolution | 78 passed |
| App bundle/launcher | 22 passed |
| New migration suite: C/C++ layout+linkage, source inventory, trusted local TLS, untrusted TLS refusal, hostname mismatch refusal | 5 passed |
| Existing Rust 3.12 CLI integration against migrated reference | 26 passed |
| Existing universal 3.12 package/CLI regression suite | 19 passed |
| Benchmark-runner tests | 5 passed |
| ASan + UBSan build (source-only, SQLite/TLS enabled) | Passed |
| ASan + UBSan language suites and migration/local-TLS suite | 9 suites + 5 tests passed |
| Modified workflow YAML and embedded Bash syntax, standalone shell syntax | Passed |
| `git diff --check` | Passed |

Sanitizer runs use `ASAN_OPTIONS=detect_leaks=0` for the existing retained-object
pools/known exit-time retention and `UBSAN_OPTIONS=halt_on_error=1`. This is not a
claim of leak freedom. No new sanitizer suppression or disabled C++ diagnostics
was added. Non-fatal pre-existing truncation/format/switch warnings remain; this
migration is not a claim of a warning-free codebase.

Initial test-invocation corrections: several older shell suites hardcode
`interpreter/build/mozhi` rather than accept a positional binary path. Their first
runs against a separate output directory therefore failed to find the intended
binary. Rebuilding at the expected path and rerunning the full make test target
passed. The external raw.githubusercontent.com HTTPS probe is blocked by the
sandbox host allowlist; it was visibly skipped in the final offline run. Local
trusted/untrusted/hostname TLS tests all executed successfully.

Development-only header sources used locally: SQLite amalgamation checkout
`15d0ff10ebc7e7225eced1de84bb52137000899b` and OpenSSL 3.0.18 checkout
`c10e643222ce5a185f2980d7352d545afacb0fed` (configured/generated headers),
both under ignored `interpreter/build/cpp-tools/`. System libraries were linked;
these checkouts are not new shipped dependencies. Disposable build/test logs
are under ignored `interpreter/build/cpp-validation/`.

**Not locally validated:** Clang, ARM64 execution/cross-build, Windows, macOS,
Zig static release builds, release packaging/signing/publication. No performance
claim is made. No commit, push, release, deployment or workflow dispatch was
performed for this migration task.
