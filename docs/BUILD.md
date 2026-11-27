# Project builds and native releases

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

`mz run main.mz` explicitly executes that source with the C interpreter,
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

The pipeline is **Mozhi source → Rust front end → generated C → host C
compiler → executable machine code** (ELF on Linux). It does not package an
interpreter with source hidden inside it, and it is not a shell launcher.
The intermediate C and compiler staging directory are removed after the
build. C++, direct Rust source output, assembly output, cross-compilation
and shared-library/compiled-module imports are not implemented by this mode.

Build the Rust compiler once:

```sh
cargo build --release --manifest-path mozhi-fast/Cargo.toml
export MOZHI_FAST_BIN="$PWD/mozhi-fast/target/release/mozhi-fast"
```

Alternatively, put `mozhi-fast` on `PATH`. Install a C compiler (`cc`, GCC or
Clang); set `CC` to its executable path to override `cc`. `CC` and
`MOZHI_FAST_BIN` are executable names/paths, not shell command strings.
Rust and the C compiler are build-time requirements, not requirements for
running the resulting executable. On Linux, normal system C/math shared
libraries may still be required; this is not a static or universal binary.
Build separate artifacts for each supported OS/architecture/ABI. The npm
launcher does not download or install the Rust compiler automatically.

Direct compiler commands:

```sh
mozhi-fast build main.mz --target native -o calculator --release
mozhi-fast build main.mz --target native -o calculator --debug
mozhi-fast build main.mz --target c -o calculator.c
```

### Current native language subset

Supported: numeric scalar bindings (`let`, `var`, implicit assignment,
`const`), numeric functions and recursion, arithmetic/comparisons/logical
operators, `if`/`else`, `while`, C-style `for`, `break`/`continue`, and
`echo`/`print` with numeric expressions and literal strings. Math calls:
`sqrt`, `abs`, `floor`, `ceil`, `round`, `exp`, `log`/`ln`, `pow`, `min`,
`max`, `int`, `float`.

Native values currently use C `double`, **not** Mozhi's full dynamic type
system or exact 64-bit integer semantics. Integer literals beyond the exact
binary64 range are rejected. Accumulated values can still lose precision.
Do not use this mode for exact large-integer arithmetic. Strings are only
supported as literal print arguments, not variables, parameters, or returns.
Math/domain behavior follows the C math library rather than the native
interpreter modules. Multi-argument printing concatenates values.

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

```sh
cargo test --manifest-path mozhi-fast/Cargo.toml
cargo build --release --manifest-path mozhi-fast/Cargo.toml
make -C interpreter
python3 tests/native_build_test.py
node --test tests/native_package.test.js
```

Native integration tests need both built compilers and a C compiler. They
verify real executable bytes and execution without source, failed-build
preservation, output-path protections, TOML validation, and the
build → package → install → run/source-import flow. No publishing credentials
or external registry requests are needed for these tests.
