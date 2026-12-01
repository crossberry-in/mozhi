# Project builds and native releases

## Mozhi 3.11.0 native: MZX versus executable

```sh
mz run h.mz
mz build h.mz                      # h.mzx: typed MIR artifact
mz run h.mzx                       # execute through Mozhi
mz build h.mz --standalone -o h     # host ELF executable
./h
```

`./h.mzx` is not supported; `chmod +x` does not convert its format. Without `-o`,
standalone output is `h.native`. Standalone embeds the program/runtime with lazy
JIT, not AOT. No source, installed Mozhi, Node or host compiler is needed to run
it, but matching Linux/system libraries and permission for JIT are required.

The native 3.11 project subset uses `[build] mode = "mzx"` or `"standalone"`,
`output = "dist/hello.mzx"` (or `"dist/hello"`) and `opt_level = 0` or `1`.
With no path, build/run/check use the project entry or `main.mz`; an explicit
path bypasses config. Do not copy 3.10 `--mode native` / `--release` flags into
3.11 commands. Read the [native build manual](native311/build.md) and
[language/function/variable guide](native311/language.md).

## Mozhi 3.10.0 project builds (compatibility CLI)

**The remainder of this page documents 3.10 unless explicitly labeled 3.11.**


Mozhi 3.10.0 is published on npm with one public CLI (`mozhi`, alias `mz`).
The Linux x64/ARM64 npm binaries include the internal compiler. A host C
compiler and development libraries are still required for native builds;
Rust is not a user-side requirement.

## Install and build a numeric program

```sh
npm install -g @crossberryweb/mozhi@latest
mz --version                       # Mozhi 3.10.0
mkdir numeric-demo
cd numeric-demo
printf 'echo(6 * 7)\n' > main.mz
mozhi build --mode native --release -o dist/release/demo
./dist/release/demo                 # 42
```

`mz build` is equivalent to `mozhi build`. To use a specific compiler,
set `CC` to its executable name/path, not a shell command with flags.
The generated executable runs without Mozhi, Rust or a compiler installed,
though it may depend on normal system libraries.

## Configure project mode

Mozhi supports two explicit `[build]` modes in `mozhi.toml`:

```toml
[project]
name = "calculator"
version = "0.1.0"
entry = "main.mz"

[build]
mode = "native"                  # "interpreter" (default) or "native"
output = "dist/release/calculator"
release = true                   # true: -O3; false: -O0 with debug symbols
```

```sh
mz build                         # uses [build]
mz run                           # runs the configured project mode
./dist/release/calculator         # run machine code directly; no Mozhi runtime

mz build --mode native --release -o release/calculator
mz build --mode native --debug -o debug/calculator
mz build --mode interpreter -o dist/calculator.mz
```

`mz run main.mz` explicitly executes that source in interpreter mode,
regardless of project mode. `mz run` without a file reads `mozhi.toml`;
with no project file it retains the missing-script diagnostic. `dev`,
`serve`, and tests remain interpreted.

Output paths are project-relative. Absolute paths, `..`, symlink output
folders/files and overwriting the entry source are rejected. A failed
native compilation preserves the previous executable. Default output is
`dist/<name>.mz` for interpreter mode or `dist/release/<name>` for native
mode; configure `output` for a different name or debug destination.
Unknown `[build]` keys and incorrect field types are errors, not ignored
feature switches. Existing projects without `[build]` retain source bundling.

## How native compilation works

Native mode creates an executable from the supported Mozhi language subset. It does not bundle the full interpreter. Cross-compilation and compiled-module imports are not currently supported.

There is one language and one public CLI: `mozhi`, also available as `mz`.
Native-enabled builds link the internal Rust compiler into that executable;
there is no separate compiler command to install or put on `PATH`.
`MOZHI_FAST_BIN` is not used by the public CLI.

```sh
mozhi build --mode native --release -o dist/release/calculator
mz build --mode native --debug -o debug/calculator
```

A **host C compiler** (`cc`, or an executable path in `CC`) and its normal
linker/development libraries are still required when building machine code.
Rust is needed only to build Mozhi itself from source, not by users of the
prebuilt native-enabled CLI. The resulting program needs neither Mozhi nor
a compiler to run. Normal system libraries may still be required; build
separate artifacts for each OS/architecture/ABI.

### Building the unified CLI from source

```sh
make -C interpreter                 # C++17 + C toolchains, SQLite headers, Rust toolchain
# Optional source-only runtime, with native compilation explicitly disabled:
make -C interpreter clean
make -C interpreter MOZHI_NATIVE=0
```

The default Makefile links `mozhi-fast/src/embedded.rs` as a private static
library. That directory is an implementation detail, not another language
or user-facing product. Clean before changing `MOZHI_NATIVE` or target flags.
The npm release workflow links this library into both Linux x64 and ARM64
assets and smoke-tests native builds through both installed command aliases.
The raw release workflow also embeds the compiler for its Linux targets.
Its legacy macOS/Windows cross-build paths remain source-only (they report
native mode as disabled rather than requiring another Mozhi command);
embedding and validating native mode in those release paths is still pending.
Older published npm 3.9.0 and existing prebuilt artifacts are unchanged by
these source changes. The 3.10.0 npm release distributes the unified CLI.

### Unreleased source-tree integer optimization

The current source tree adds a conservative, range-proved integer path with
`uint32_t`, `uint64_t` and `int64_t` storage, exact integer output, safe modulo
lowering, constant propagation and loop-invariant motion. This is **not** in
the immutable npm 3.10.0 package. Unproved programs retain the general numeric
emitter rather than receiving speculative unsigned rewrites.

Source builds also accept `--profile debug|release|performance|portable`:

```sh
mz build --mode native --profile portable -o dist/release/tool
CC=clang mozhi build --mode native --profile performance -o dist/local/tool
```

`[build] profile = "portable"` is the TOML equivalent and overrides `release`
when both are set. CLI profile/debug/release settings override TOML; the last
such CLI flag wins. Performance mode explicitly opts into supported host
`-march=native` tuning after a target/flag probe; portable/release do not use
host-specific flags. `CC` is one executable name/path, not a shell command.
See the [proof and profile design](NATIVE_INTEGER_OPTIMIZATION.md) and
[measured 500M-iteration results](NATIVE_OPTIMIZATION_REPORT.md).

### Current native language subset

Supported: numeric scalar bindings (`let`, `var`, implicit assignment,
`const`), numeric functions and recursion, arithmetic/comparisons/logical
operators, `if`/`else`, `while`, C-style `for`, `break`/`continue`, and
`echo`/`print` with numeric expressions and literal strings. Math calls:
`sqrt`, `abs`, `floor`, `ceil`, `round`, `exp`, `log`/`ln`, `pow`, `min`,
`max`, `int`, `float`.

The published 3.10.0/general numeric path does not provide the full dynamic
type system or exact 64-bit integer semantics. On that path, integer literals
beyond the exact binary64 range are rejected. The unreleased proved integer
path can preserve exact int64 values, but is not a full replacement for the
general emitter. Accumulated values can still lose precision.
Do not use this mode for exact large-integer arithmetic. Strings are only
supported as literal print arguments, not variables, parameters, or returns.
Math/domain behavior may differ from interpreter modules. Multi-argument printing concatenates values.

Imports (including native `web`/`db` modules and installed packages), arrays,
maps, closures, structs/enums, dynamic methods, variadic/default parameters,
and other unsupported constructs fail with an error instead of being
silently omitted. Use interpreter mode for full-stack applications and
source modules. This is a restricted AOT compiler, not yet a full replacement
for the interpreter.

### Performance

Release builds use `-O3`. Actual execution speed depends on the program,
hardware, system load, I/O and process startup. **No fixed 0.002 ms runtime
is guaranteed or claimed.** Measure build time, process startup, and the
computation itself separately; printing and short-lived process startup can
dominate a tiny calculation.

## Publish source modules with an optional native tool

A runnable executable is not an importable Mozhi module. Packages retain
source for imports and can additionally distribute a manifest-declared tool:

```toml
[package]
name = "calculator"
version = "0.1.0"
entry = "src/mod.mz"               # library source used by import
binary = "dist/release/calculator" # optional packaged executable

[project]
name = "calculator"
entry = "main.mz"                  # separate numeric command-line program

[build]
mode = "native"
output = "dist/release/calculator"
release = true
```

Keep `[package]` before `[project]` in this combined manifest: the existing
lenient package reader uses the first matching field. The project reader
uses `[project]` explicitly.

```sh
mz pkg build . --native           # explicitly build declared binary, then ZIP
mz pkg publish . --native         # explicitly build, then existing GitHub publish
# Or: mz build, then mz pkg build / mz pkg publish to package existing output
mz install ./calculator.mz.pkg.zip --local
./.mozhi/pkg/calculator/dist/release/calculator
```

`--native` on author-side package commands performs a release build and sets
its output to the manifest's `binary` path. Publishing retains existing
GitHub authentication/tag/release behavior and checksum verification. It
includes the built bytes in the ordinary `.mz.pkg.zip`; it does not publish
to NxMirror or create a portable multi-platform release automatically.

`binary` must name an existing canonical relative file inside the package,
not a source or manifest. Install verifies package/archive integrity as
before and restores execute permission **only** for that declared tool.
It never builds packages, runs hooks, executes downloaded binaries or adds
them to `PATH` automatically. Trust the package author before importing or
running installed code. Import behavior remains unchanged:

```mozhi
import calculator
# Calls functions from src/mod.mz, not from the native executable.
```

Example: `examples/native-cli/` contains both an importable library and a
separate scalar CLI. Compiled-only package imports will require a future
module format and loader; this release does not pretend executables can be
imported as libraries.

## Tests

Run contributor commands from the repository root. C/SQLite development
files, Rust, Python 3 and Node.js are required for the complete set.

```sh
make -C interpreter
make -C interpreter test-native-integers
python3 tests/unified_build_test.py
python3 tests/native_build_test.py
python3 tests/npm_package_test.py
node --test tests/nxmirror.test.js tests/native_package.test.js
cargo test --manifest-path mozhi-fast/Cargo.toml
```

Native integration tests verify executable creation and execution, failed-build preservation, output-path protections, configuration validation, and the build → package → install workflow.

See the [3.10.0 publication record](releases/3.10.0.md) for the verified
public installation checks and the registry-propagation caveat.
