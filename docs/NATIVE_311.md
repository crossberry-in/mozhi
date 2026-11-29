# Mozhi 3.11 native development toolchain

**Implemented, experimental: `3.11.0`. Not the completed 3.11.0 release.**
The published `@crossberryweb/mozhi@3.10.0` remains unchanged and Node-launched.
Its existing language, package, app and web features have not been deleted or
silently redirected into this incomplete native implementation. The opt-in Rust
binary below is a build mode of the same language project, not a separately
installed compiler product. Do not replace a working 3.10 installation yet.

## User guide: build, run and syntax

Start with the [getting-started walkthrough](native311/getting-started.md).
`mz build h.mz` produces `h.mzx` for `mz run h.mzx`, **not** direct `./h.mzx`.
Use `mz build h.mz --standalone -o h` then `./h` for an executable; `chmod +x`
cannot turn MZX into one. Standalone still uses lazy JIT, not AOT.

For source code, use [variables](native311/variables.md) (`let`, `const`, `=`,
`+=`) and [numeric functions](native311/functions.md) (`fn`, explicit `return`).
The [language reference](native311/language.md) and [examples](native311/examples.md)
show complete supported programs. Do not copy default/string function arguments,
imports or web APIs from the 3.10 manual into this experimental scalar profile.

The NXC runtime `admin/mozhi@3.11.0` was published after native x64/ARM64 CI;
`admin/mz-installer` is still unpublished. See [publication evidence](MZ_INSTALLER_REPORT.md).
This does not make the native profile full-language ready or publish npm 3.11.

## Offline documentation

`mz help` and `mz help language|compiler|runtime|jit|mzx|build|run|install|examples`
work offline, outside the checkout. Topics are compiled into the executable so
runtime help never depends on cwd, environment paths or a missing registry.
The same [local manual](native311/index.md) is included under `docs/` in packed npm
candidates. Unknown topics exit 1 and list available names. All runnable manual
examples are validated as source and MZX at O0/O1 by `tests/native311_docs_test.py`.
This is a manual for the implemented profile, not full-language compatibility.

## Build and execute

Requires Rust/Cargo 1.85.0 or newer, and the host's normal Rust linker/development
libraries **to build Mozhi itself**. There are no third-party crates in this slice.
Building/running `.mz`/`.mzx` with the resulting binary needs **no C compiler,
Node, Python, shell, downloads, registry or cloud service**. The runtime is Rust;
libc `snprintf` is used through a bounded fixed-format FFI for legacy float display.

```sh
cargo build --locked --offline --release -p mozhi -p mozhi-engine
./target/release/mz --version
./target/release/mz run tests/fixtures/native311/scalar.mz
./target/release/mz build tests/fixtures/native311/scalar.mz -o target/scalar.mzx
./target/release/mz verify target/scalar.mzx
./target/release/mz inspect target/scalar.mzx
./target/release/mz run target/scalar.mzx --stats
./target/release/mz build tests/fixtures/native311/scalar.mz --standalone -o target/scalar
./target/scalar
```

`build` defaults to portable MIR-only MZX. `--standalone` embeds that MZX and the
Rust runtime in a native host executable: it still uses lazy JIT, **not AOT**.
It needs neither source files nor a Mozhi installation, but still needs the declared
OS/system libraries. `--native` fails explicitly: AOT is not implemented.
Direct `./file.mzx` is not an OS executable and has no binfmt registration; use
`mz run file.mzx`. The standalone launcher executes its embedded entry, not CLI args.

Standalone container v2 stores raw MZX in the ELF `.mozhi.mzx` section and a
read-only/loadable `.mozhi.mode` marker. A dedicated startup entry executes it
before CLI argument/project processing. Normal GNU strip variants preserve both;
missing/invalid payloads produce an error, not CLI help. Program arguments are
currently ignored. See [offline standalone help](native311/standalone.md).
The earlier EOF-trailer container did not survive stripping: rebuild old outputs
with the fixed compiler; deleted payloads cannot be recovered from stripped files.
MZX 1.0 and runtime ABI 1 do not change. This is not signing or encryption.

### Project configuration and flags

Explicit source paths do not silently inherit project settings. With no path,
`run`, `build` and `check` read a strict documented TOML subset from `mozhi.toml`
in the current directory (64 KiB limit), or default to `main.mz` if absent:

```toml
[project]
name = "sample"
entry = "main.mz"

[build]
mode = "mzx" # or "standalone"; ONE mode, not conflicting booleans
output = "dist/sample.mzx"
opt_level = 0 # 0 or 1
```

Supported project metadata keys are `name`, `version`, `description`, `license`.
Unknown sections/settings, duplicate keys/tables and unsupported string escapes
fail. This is not a general TOML parser. Legacy `interpreter` mode stays in 3.10;
legacy `native` means AOT and is not silently reinterpreted as JIT. Migrate the
project deliberately when trying the development CLI.

- `-O0` default: no MIR optimization passes.
- `-O1`: deterministic local constant-copy/truthiness folding, constant branches,
  and unreachable-block pruning; verifies before and after. No arithmetic folding,
  failing-operation DCE, inlining, register allocation or loop optimization claim.
- `run --fuel N`: at most N entered basic blocks; hard maximum 1 billion.
- `run --deny-output`: deny stdout capability.
- `run --stats`: per-function state, compile count/time/code size and entered blocks.
- `--json` before the command: machine-readable error envelope on stderr.
- `check`: compile/verify only. `inspect`/`verify`: no JIT or program execution.
- Errors exit 1, success 0; native signals are not converted to success.
- UTF-8 source/arguments/paths; bounded Unicode string literals. ASCII identifiers.
- No environment-variable compiler override, module lookup or implicit downloads.
- Explicit outputs use same-directory exclusive temporary files and atomic rename;
  source overwrite and output symlinks are rejected. Parent directories are trusted
  user-chosen paths, NOT a race-proof filesystem sandbox. Output is not signed.

## Supported experimental language profile

- Exact signed i64 and binary64 numbers, booleans, immutable UTF-8 string literals.
- `let`, `const`, implicit local assignment, compound arithmetic assignment.
- `+ - * / %`, numeric comparisons, boolean `!`, lazy `and`/`or`, truthiness.
- Braced blocks, `if`/`else if`/`else`, `while`, C-style `for`, `break`, `continue`.
  Native `for` conditions must be Bool or omitted; for-in/ranges are unsupported.
- Named functions with Number parameters, explicit Number returns on all paths,
  recursion and mutual recursion. No function captures or mutable global capture.
- One-argument `echo`/`print` with legacy scalar float formatting.

Integer overflow promotes to float, integer `/` truncates toward zero, integer `%`
preserves signed remainder. Division/remainder by zero is an error. MIN/-1 division
promotes; remainder returns zero. MIN negation promotes rather than causing C UB.
Float remainder deliberately errors instead of reproducing the legacy unsafe casts.
Calls preserve left-to-right operand/argument snapshots before later side effects.
A variable cannot change MIR type; Number may change between integer and float.
Functions returning Bool/String or falling through without an explicit Number return
are rejected. `echo` has an internal zero result; do not rely on it as a value.
Output is buffered and committed on successful completion, not streamed before an
error. Runtime errors therefore currently discard earlier buffered output.

**Not implemented in this native profile:** null/collections, string operations,
closures, captured globals, default/variadic arguments, for-in/ranges/match,
classes/enums/traits, exceptions, async, language threads, native stdlib modules,
package/app management, web/SQLite/HTTP, a managed heap or GC. Existing 3.10 support
for those features remains on the original path. Unsupported syntax is an explicit
error, never an empty placeholder, auto-download or bytecode/interpreter fallback.
This is why the native path has not replaced the published CLI.

## MIR, runtime and security

[Design and binary schema](NATIVE_311_DESIGN.md) documents typed mutable-slot MIR,
forward must-initialization at joins, IDs/types/arity/control-flow verification,
format bounds, independent version numbers and code-memory ownership.
MZX holds MIR, types, symbols and literal data, not original source or JavaScript.
CRC32 is corruption detection, **not authentication**. Unsigned local MZX is accepted
only after complete structural and MIR validation. Signing/trust enforcement remains
unimplemented. No arbitrary native library/symbol imports or plugin payloads.

Functions compile once on first call, using native control flow and individual
checked numeric runtime intrinsics. The emitter retains stack slots between operations. x64 has guarded signed
integer add/subtract/multiply/comparison fast paths and checked helper slow paths;
ARM is still the helper baseline. There is no register allocator or Rust/C-speed claim. A OnceLock serializes compilation;
success/failure is cached, recursive dispatch occurs after publication, and shared
Engine calls have isolated output/fuel/errors. Code is retained to Engine teardown
(no eviction); active Arc ownership keeps RX memory alive. No self-modification.
The only capability currently exposed to programs is bounded stdout; no fs/network/
process/environment/FFI intrinsics. Native JIT is **not an OS security sandbox**.

### Shared and embedded hosting

`cargo build -p mozhi-engine` builds Rust rlib, staticlib and `libmozhi_engine.so`.
The CLI/standalone statically embed the same Rust Engine implementation. C hosts
can load MZX with the **experimental** API in
`runtime/engine/include/mozhi_runtime.h`. Query ABI version before creating a handle.
A handle can be run concurrently, but freeing it requires quiescence. Input/output/
error buffers are host-owned and disjoint. No Rust allocation is freed by C; free
opaque handles only through the library. All ABI calls catch Rust panics.
This does not establish a stable public extension/plugin ABI or platform loader
security. Host dynamic-library search paths are the host application's responsibility.

## Platform status

| Target | Current evidence |
|---|---|
| Linux x86-64 GNU | Locally built/executed; native CLI/JIT/shared/standalone/package tests |
| Linux AArch64 GNU | Encoder/cache flush implemented; native CI configured; **not run locally** |
| musl, macOS, Windows | Unsupported in new native runtime; no packages manufactured |

Native instruction baseline is x86-64/SSE2 or ARMv8-A/AAPCS64 with no optional host
CPU tuning. Hand-emitted ENDBR64/BTI landing hints are not a claim of full CET/PAC/CFI
support. Unwind/debug/profiler metadata remains a release blocker. JIT prohibition
fails closed. System-library and minimum GLIBC requirements come from inspected
binaries; do not rename a binary to claim another CPU/libc. CI configuration is not
evidence of a passing platform run.

## Native installation/distribution development tests

Stage only on the actual target native runner after running tests:

```sh
python3 scripts/native311_package.py --binary target/release/mz \
  --target x86_64-unknown-linux-gnu --output target/native-npm --deb
(cd target/native-npm && npm pack --dry-run && npm pack)
# Test/use the local tarball; no package has been published:
npm install --prefix /tmp/mozhi-native-test --ignore-scripts /absolute/path/to/package.tgz
```

Native staging currently emits `private:true` packages to prevent accidental
publication before release gates pass. `--primary` stages a main-name
`@crossberryweb/mozhi@3.11.0` candidate restricted to the actual runner tuple,
not a fake universal package. Historical `npm/package.json` remains the old 3.10
shipping manifest; `npm/native-package.json` is the new 3.11.0 candidate template.

Per-target packages use native ELF `bin` targets and `os`, `cpu`, `libc` metadata,
no JS, no Node engines and no lifecycle downloaders. Both aliases link to the
same native executable. There is no untested meta-package bin forwarding. npm needs
Node **at installation time only**. Package staging validates ELF architecture,
dependency allowlist, actual native version execution and GLIBC symbol requirements.

`--deb` builds a Node-free Debian/Ubuntu package with both aliases, system-library
dependencies and licenses. `.deb` extraction/execution is tested; privileged system
installation/upgrades are **not** tested. It would install `/usr/bin/mz` and `/usr/bin/mozhi`:
review conflicts with an existing install before any `sudo dpkg -i` operation.
Alternatively copy the built executable into a user-selected directory and symlink
`mozhi` to `mz`; no Node is needed for that installation path either.

Archives include licenses, Rust notices, SHA256 and an explicitly **incomplete**
CycloneDX source-component inventory. Transitive OS/Rust audit, signed provenance,
release attestations, complete SBOM and protected publication remain release gates.
No publication command or credentials are added to the new CI workflow.

## Validation commands

```sh
cargo test --locked --offline --workspace --all-targets
cargo build --locked --offline --release -p mozhi -p mozhi-engine
MOZHI_311_BIN="$PWD/target/release/mz" \
MOZHI_311_LIB="$PWD/target/release/libmozhi_engine.so" python3 -B tests/native311_test.py
python3 -B tests/native311_package_test.py
python3 -B tests/native311_docs_test.py
python3 -B tests/native311_standalone_test.py
python3 -B tests/native311_trace.py --binary target/release/mz
python3 -B tests/native311_fuzz_smoke.py --binary target/release/mz --cases 2000
cargo build --locked --offline --release -p mozhi-engine --example native311_bench
python3 -B benchmarks/native311.py --output target/native311-baseline.json
```

The mutation runner has bounded cases, timeouts and fixed seeds, and does not execute
mutated payloads. It is **not coverage-guided fuzzing** or a security certification.
The direct-MIR seeded oracle adds 128 loop programs, O0/O1 and first/warm
execution comparisons independent of frontend lowering. A Linux seccomp test
rejects JIT executable-memory finalization and asserts failure without a fallback;
the syscall tracer also checks actual RW→RX transitions and rejects W+X attempts.
Golden fixtures freeze canonical draft bytes; every truncation and rechecksummed
mutation exercises negative parsing. Additional coverage-guided JIT/MIR/optimizer
fuzzing, Miri where applicable and instrumented-std sanitizer review remain required.

See [implementation evidence and remaining gates](NATIVE_311_IMPLEMENTATION.md).
