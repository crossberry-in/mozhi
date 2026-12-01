# One Mozhi CLI

## Select the installed version

The examples below describe **3.10**. If `mz --version` reports the experimental
**3.11.0 native scalar toolchain**, use its [manual](native311/index.md) instead:

```sh
mz run h.mz
mz build h.mz                     # artifact: h.mzx
mz run h.mzx                      # not ./h.mzx
mz build h.mz --standalone -o h
./h
```

Native 3.11 uses `mzx` / `standalone` project modes and `-O0` / `-O1`, not the
3.10 `native` / `interpreter` modes and `--release` / `--debug` flags below.
Standalone is embedded lazy JIT, not AOT. Its numeric functions and variables
are documented under [language](native311/language.md),
[functions](native311/functions.md) and [variables](native311/variables.md).

## 3.10 compatibility architecture


Mozhi is one language. Its public command is `mozhi`, with the equivalent
short alias `mz`. Native compilation is a build mode of that command:

```sh
mozhi build --mode native --release -o dist/release/tool
mz build --mode native --debug -o debug/tool
```

One TOML setting selects execution/build mode:

```toml
[project]
name = "tool"
entry = "main.mz"

[build]
mode = "native" # or "interpreter", the compatibility default
output = "dist/release/tool"
release = true
```

`mozhi run` uses the project mode; `mozhi run file.mz` explicitly interprets
that file. Source bundling, syntax, interpreter modules and packages remain
available. This change does not promise full native/interpreter parity.

## Internal implementation

The default `interpreter/Makefile` compiles `mozhi-fast/src/embedded.rs` into
a private Rust static library and links it into the main C executable.
The directory name is historical: it is not another language or an installed
compiler product. The public CLI never searches for or invokes `mozhi-fast`,
and ignores the old `MOZHI_FAST_BIN` setting. The standalone Cargo VM binary
is retained only for contributor tests and performance experiments.

C passes borrowed paths and a caller-owned diagnostic buffer through a small
ABI. Rust allocations never cross that boundary. Unwind-enabled builds catch
Rust panics before returning to C. Supported programs are lowered to C and
compiled with the host `cc` (or an executable path in `CC`), without a shell.
Build errors preserve the previous executable and clean temporary files.

Users of prebuilt native-enabled Mozhi need a host C compiler and development
libraries, **not Rust or another Mozhi CLI**. Building Mozhi itself requires
C/SQLite development files and a Rust toolchain:

```sh
make -C interpreter
python3 tests/unified_build_test.py
cargo test --manifest-path mozhi-fast/Cargo.toml
```

A C-only source runtime remains an explicit build choice:

```sh
make -C interpreter clean
make -C interpreter MOZHI_NATIVE=0
```

It diagnoses native mode as disabled; it never falls back to another product.
Clean before changing this option or cross-compilation flags. Cross builds
can pass `RUST_TARGET_FLAGS`, `NATIVE_LDLIBS` and `CC` as appropriate.

## Native limits

The current emitter is restricted to numeric scalar functions, control flow,
math calls and literal printing. It uses binary64 numbers, not the full
interpreter's integer/type semantics. Imports, arrays, maps, closures and
other unsupported constructs fail rather than being silently omitted.
Use interpreter mode for full-language applications. Outputs are host-specific
machine-code executables; no fixed runtime or Rust-level speed is promised.

## Validation and distribution status

Locally verified on Linux x64:

- 6 embedded Rust tests and 6 focused unified-command tests.
- 15 native/configuration/package lifecycle tests; also passed with C ASan and
  fatal UBSan (leak detection disabled, not a claim of leak freedom).
- 23 resolver, 4 npm assembly, 22 Node package-manager tests.
- 9 runtime regression tests and 5 benchmark-runner tests.
- All 10 existing `.test.mz` unit files.
- Static Linux x64 and ARM64 executables cross-built with Rust std + Zig.
- An assembled npm tarball was installed locally; **both installed aliases**
  built and ran a real native executable with `MOZHI_FAST_BIN` pointing to a
  nonexistent file. The package exposes only `mozhi` and `mz`, with no
  separate compiler executable. This validation did not execute the ARM64 build.

The npm **3.10.0** release is published and was independently verified as
`latest`, including a fresh public install and native builds through both
aliases. See the [publication record](releases/3.10.0.md): the Actions run's
immediate registry check timed out, but subsequent public verification passed;
the package was not republished. Existing npm 3.9.0 artifacts are immutable
and unchanged. Legacy macOS/Windows raw cross-build paths remain source-only.
The pre-existing full-suite live HTTPS failure and partial performance matrix are not resolved
or reclassified as successful by this integration.
