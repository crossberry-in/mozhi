# Mozhi Programming Language

<div align="center">
  <img src="docs/assets/mozhi-logo.png" alt="Official Mozhi logo" width="160" />
  <br />
  <img src="docs/assets/mozhi-banner.png" alt="Official Mozhi banner — Code in Your Language · மொழி" width="960" />

**Mozhi language · native compiler/runtime · web platform · packages · apps**

</div>

The banner represents Mozhi's vision. Current implementation and platform
support are described below; not every capability shown is available in 3.12.

Mozhi has two distinct CLI profiles. Check `mz --version` before following a
workflow: the experimental native toolchain does not yet implement the full
language, web APIs or package commands available in the older npm distribution.

| Profile | Status | What it supports |
| --- | --- | --- |
| **3.12.0 experimental native** | Current source development; no 3.12 package published | Scalar language, lazy native JIT, stdin, legacy MIR and new integrity-checked MZX packages, host-Linux standalone executables |
| **3.11.0 experimental native** | Earlier NXC runtime publication | Inherited scalar/JIT workflow; cannot read the new MZX package 2.0 envelope |
| **npm 3.10.0** | Earlier published full-language CLI | Interpreter, web platform, package/app commands and a separate C-based native-build subset |

## Live development

The interpreter ships a live development ecosystem: `mz dev app.mz` watches
the file (and its local imports), restarts on save with a stable-file
check, streams the program's output live, shows per-run diagnostics at the
exact source position, prints the git-style diff each restart applied, and
exposes a JSON-lines protocol for editors. See
[docs/LIVE_DEV.md](docs/LIVE_DEV.md).

## Official website

The Next.js website lives independently in [`site/`](site/README.md). Netlify is
configured to build only `site/` and publish its static `out/` directory. Website
sources are excluded from Mozhi source release archives and runtime packages;
website-only updates do not publish or change the language runtime.

```sh
cd site
npm ci
npm run dev
```

## Interpreter source migration to C++17

The project-owned interpreter/runtime sources now use **C++17** (`interpreter/src/*.cpp`
and `interpreter/src/modules/*.cpp`). Build them with `make -C interpreter` using
`CXX=g++` or `CXX=clang++`, a C compiler for vendored SHA/SQLite code, SQLite
headers and the Rust toolchain for the embedded native compiler. OpenSSL headers
are optional for TLS support. C-callable headers and the Rust C ABI remain in use.

This is a source migration, not a new language feature or published binary.
The separate Rust 3.12 compiler/JIT is unchanged. Generated C for the older
native-build pipeline, vendored libraries and historical benchmark fixtures
remain C intentionally. See the [migration report](docs/CPP_MIGRATION.md) for
scope, build commands and validation.

## Native 3.12.0 quick start

Build the development CLI from this checkout with a Rust toolchain and host
linker on supported Linux x86_64 or AArch64 systems:

```sh
cargo build --offline --locked --release -p mozhi -p mozhi-engine
./target/release/mz --version       # Mozhi 3.12.0 (experimental native)
```

Use `./target/release/mz` for the commands below, or add `target/release` to
`PATH`. This does not update an existing npm/NXC installation. Using the built
CLI needs neither Rust nor Node.js; building Mozhi itself needs development tools.

Save as `app.mz`:

```mozhi
fn add(a, b) {
    return a + b
}
echo("Hello from Mozhi")
echo(add(20, 22))
```

Expected output: `Hello from Mozhi`, then `42` on the next line.

```sh
mz run app.mz
mz build app.mz --format mzx --mode portable -o app.mzx
mz inspect app.mzx
mz verify app.mzx
mz app.mzx                         # also: mz run app.mzx
mz build app.mzx --format bin --mode native -o app
./app
mz inspect app
mz verify app
mz help universal
```

### Universal Build System — phase 1, not the complete system

- **Implemented:** a deterministic, custom **MZX package 2.0** envelope with a
  bounded manifest/index, one scalar MIR artifact, SHA256 integrity checks and
  semantic MIR verification before execution. Inspect/verify do not execute code.
- **Compatible:** default `mz build app.mz` still emits legacy **MIR 1.0**;
  3.12 reads both formats. The legacy golden artifact bytes are unchanged.
  A 3.11 reader rejects the new package major version.
- **Portable data, not universal execution:** `--mode portable` packages
  architecture-independent MIR, not WASM. Execution still uses the supported
  Linux native runtime. The standalone ELF is host-specific, embeds the lazy
  JIT (**not AOT**), and needs normal system libraries and permission to JIT.
- **Not implemented:** foreign imports/FFI, C/C++/Rust/Go/Zig adapters, embedded
  Python, WASM/WASI execution, new OS backends, dependency resolution, signatures,
  caching and multi-target builds. Unsupported modes/targets fail explicitly.
- **Integrity is not trust:** SHA256 detects corruption, not a malicious author.
  Standalone verification checks its marked container/embedded MIR, not every
  machine-code byte or dynamic dependency. Run only code you trust.

The native project reader accepts `mz.toml` or legacy `mozhi.toml`, but only its
existing scalar schema—not the full proposed universal manifest. Having both
filenames is an error. MZX packages are not ZIP app/library archives, and an
`.mzx` file is not made executable with `chmod +x`.

**Validation:** native Linux x86_64: 52 Rust tests passed (1 existing ignored),
19 package/CLI, 26 integration, 21 stdin, 6 standalone and 2 inherited docs tests
passed. Mutation smoke tests also completed. ARM64 execution for this change
has not been verified; earlier ARM64 results belong to earlier 3.11 revisions.
No Windows/macOS/WASM execution or complete universal-system support is claimed.

Read the [phase-1 guide](docs/native312/universal.md),
[engineering design and roadmap](docs/UNIVERSAL_312_DESIGN.md),
[exact package format](docs/UNIVERSAL_312_FORMAT.md), and
[validation/status report](docs/UNIVERSAL_312_REPORT.md).
The installer remains 3.11-only; **no 3.12 runtime package has been published**.

## Native terminal input (inherited from 3.11)

```sh
mz - <<'MZ'
echo("Hello from Mozhi")
let x = 100
echo(x * 2)
MZ
```

This prints `Hello from Mozhi` and `200`. Custom quoted heredoc delimiters,
`cat program.mz | mz -`, `mz - < program.mz` and `mz run -` work without a
temporary source file. Source uses the existing native pipeline; UTF-8 input is
bounded to 1 MiB, with existing fuel/output/compiler limits. See
[stdin help](docs/native311/stdin.md) and the [phase report](docs/NATIVE_311_SCRIPTING_REPORT.md).

This is **phase 1**, not full native scripting. Shell/HTTP/JSON/Base64/fs/pathlib,
arrays/objects, imports and try/catch remain unimplemented in this native profile.
`--allow-shell` is not yet accepted. Rebuild/reinstall to get the new CLI/offline
help. This source feature does not imply a new package publication.

## Inherited native scalar syntax and legacy build workflow

These commands work in the **3.12 experimental native scalar** profile and
were inherited from 3.11; they are not the npm 3.10 workflow below. The earlier NXC runtime
`admin/mozhi@3.11.0` was published after native x64/ARM64 CI;
`admin/mz-installer` remains unpublished. See the [publication report](docs/MZ_INSTALLER_REPORT.md).

Save as `h.mz`:

```mozhi
fn add(a, b) {
    return a + b
}
let value = 40
value += 2
const message = "hello world"
echo(message)
echo(add(value, 0))
```

Expected output: `hello world`, then `42` on the next line.

```sh
mz run h.mz
mz build h.mz                       # creates h.mzx, NOT a Linux executable
mz run h.mzx                        # correct way to run the artifact
mz build h.mz --standalone -o h      # host Linux executable with embedded lazy JIT
./h
```

Do not run `./h.mzx` or try to fix it with `chmod +x`. MZX and standalone are
different formats; standalone is **not AOT**. Use `let` for mutable variables,
`const` for constants and `=` / `+=` for updates. Functions take and return
numbers, with explicit `return`; output calls take one argument. String default
arguments, concatenation, imports and web APIs shown in the **3.10 examples
below** are not supported by the 3.12 native scalar profile.

Read the [native manual](docs/native311/index.md):
[build](docs/native311/build.md), [run](docs/native311/run.md),
[language](docs/native311/language.md), [variables](docs/native311/variables.md),
[functions](docs/native311/functions.md) and [examples](docs/native311/examples.md).
The same topics are available as `mz help build`, `mz help variables`, etc.
Markdown changes appear in embedded offline help only after rebuilding Mozhi.

## npm 3.10 quick start (full-language CLI)

Install the published CLI with **Node.js 22+**:

```sh
npm install -g @crossberryweb/mozhi@latest
mz --version                         # Mozhi 3.10.0
mozhi --version                      # same version and behavior
```

The npm distribution provides one CLI as `mozhi` and its short alias `mz`.
To pin this release, install `@crossberryweb/mozhi@3.10.0` instead of `@latest`.
See the [verified publication record](docs/releases/3.10.0.md).

### Platform and toolchain requirements

- The npm package bundles static **Linux x64 and ARM64** executables.
- Running `.mz` scripts needs Node.js 22+ and the bundled runtime; users do
  not need Rust or a C compiler for interpreted programs.
- Native builds additionally need a host C compiler (`cc`, or an executable
  path in `CC`) and its development/linker libraries. Rust is needed only
  when building Mozhi itself from source.
- macOS/Windows executables are not bundled in npm. The legacy raw-release
  paths remain source-only; this release does not claim native-build parity
  on those platforms.
- These Linux npm binaries do not include OpenSSL. Native-module HTTPS
  needs an OpenSSL-enabled Mozhi build; Node package-manager HTTPS is unaffected.

```mozhi
# hello.mz
fn greet(name = "world") {
    return "Hello, " + name + "!"
}
echo(greet("Mozhi"))
```

```sh
mz run hello.mz
mz new mysite --template web
cd mysite
mz dev
```


## npm 3.10 web platform

The web platform includes HTTP routing, HTML templates, JSON, filesystem operations, math, SQLite, and an HTTP client.

```mozhi
import web
import math

let app = web.create()

app.get("/", fn(req, res) {
    return res.json({ message: "Hello from Mozhi" })
})

app.post("/api/calculate", fn(req, res) {
    let data = req.json()
    return res.json({ result: math.pow(data.a, data.b) })
})

app.listen("127.0.0.1", 8080)
```

- **`web`** — routes, path parameters, middleware, static files, cookies,
  request limits, custom error handlers, and graceful shutdown.
- **`template`** — auto-escaping, loops, conditions, layouts, filters, and caching.
- **`json`** — parsing, serialization, and validation.
- **`math`** — numeric functions with defined interpreter error handling.
- **`fs`** — sandboxed filesystem access with traversal/symlink protections.
- **`db`** — SQLite, prepared statements, transactions, and migrations.
- **`http`** — outbound HTTP; HTTPS requires an OpenSSL-enabled build.

See the [web guide](docs/WEB_GUIDE.md), [CLI reference](docs/CLI.md), and
[working web example](examples/mozhi-web/).

## npm 3.10 packages: `mz install` and NxMirror

The npm launcher handles package commands:

```sh
mz install <name>                  # Existing registry, then NxMirror if absent
mz install nx:<name>               # Explicitly select NxMirror
mz install nx:<name>@1.2.0 --local  # Pin an exact NxMirror version
mz install @owner/repo             # GitHub release package
mz install ./tool.mz.pkg.zip       # Local package archive
mz install ./package-directory    # Local source package
mz list
mz uninstall <name>
```

Packages install into `~/.mozhi/pkg/<name>/`, or `./.mozhi/pkg/<name>/`
with `--local`. Existing legacy single-file registry libraries retain their
`.mozhi/libs/` layout. An existing registry package's download or integrity
failure is **not** retried against NxMirror.

NxMirror public installs need neither an account nor the `nxc` CLI. The
installer verifies the required archive SHA-256 and module checksum when
provided, validates package structure, rejects unsafe archive paths/links,
and installs dependencies recursively. Use `--no-deps` to skip dependencies.

### Import packages installed by `nxc`

If you already use NxMirror's separate `nxc` CLI, its default destination
works directly:

```sh
nxc install alice/mytool           # Creates nx_modules/mytool/
mz run main.mz
```

```mozhi
# main.mz
import mytool
echo(mytool.hello())

# Aliases also support hyphenated package names:
# import tool from "my-tool"
```

Mozhi finds `nx_modules/` from the importing script/package directory and
its ancestors, then from the working directory and its ancestors. This
also resolves sibling dependencies. Packages must contain `mozhi.toml` or
`package.toml` and an entry such as `src/mod.mz`; an arbitrary folder is not
an importable package. Project-local `.mozhi/pkg/` and native-module
priority are retained.

For a custom destination, use `nxc install alice/mytool -d vendor` and run
with `MZ_LIB="$PWD/vendor" mz run main.mz`. Imports execute package code but
do **not** grant extra filesystem sandbox permissions. Install only code
you trust. See the [package guide](docs/PACKAGES.md) for full resolution,
integrity, and publishing details.

## npm 3.10 C-based native release builds

This is the older npm/native-enabled source workflow, not the Rust 3.12
MIR/package/JIT workflow above. Its config and flags are not interchangeable.

Select execution/build behavior in `mozhi.toml`:

```toml
[project]
name = "calculator"
version = "0.1.0"
entry = "main.mz"

[build]
mode = "native"                  # "interpreter" is the default
output = "dist/release/calculator"
release = true                   # true: -O3; false: -O0 with debug symbols
```

```sh
mz build                         # Use the configured mode/output
./dist/release/calculator         # Run the executable directly
mz run                           # Build/run the configured project mode
mz build --mode native --debug -o debug/calculator
mz build --mode interpreter -o dist/calculator.mz
```

Native builds produce standalone executables for the supported language subset. Output paths must stay inside the project; failed builds preserve the previous executable.

**Requirements (npm 3.10.0 and native-enabled source builds):** the compiler is internal
to `mozhi`/`mz`; no second Mozhi command is needed. A host C compiler (`cc`
or an executable path in `CC`) and development libraries are required.
The built program does not require Mozhi, Rust, or a compiler to run, but may require normal system
C/math libraries. Executables are OS/architecture/ABI-specific, not universal
or automatically static.

**Current limits:** native builds support numeric scalars/functions,
recursion, control flow, selected math calls, and literal printing. They use
C `double`, not the interpreter's full exact 64-bit integer semantics.
Imports, web/database modules, collections, closures, and other unsupported
features fail explicitly. Use interpreter mode for full-stack applications
and dynamic features. No fixed **0.002 ms** runtime is guaranteed.

Explicit `mz run file.mz`, `dev`, `serve`, and tests remain interpreted.
Default interpreter builds retain source bundling. Setup and the supported
subset are documented in [Native release builds](docs/BUILD.md); see
[examples/native-cli/](examples/native-cli/) for a complete example.

### Package and publish an optional executable

Keep source as the package's importable library and declare an optional tool:

```toml
[package]
name = "calculator"
version = "0.1.0"
entry = "src/mod.mz"
binary = "dist/release/calculator"
```

Combine this with the `[project]` and `[build]` sections above, placing
`[package]` first so the lenient package reader selects the library entry.

```sh
mz pkg build . --native           # Build the declared tool, then package it
mz pkg publish . --native         # Build, then use the existing GitHub release flow
mz install ./calculator.mz.pkg.zip --local
./.mozhi/pkg/calculator/dist/release/calculator
```

Publishing requires the existing GitHub repository/tag/authentication setup.
Installation restores execute permission for the declared tool but never
builds or runs downloaded code automatically. `import calculator` still
loads `src/mod.mz`: **an executable is not an importable machine-code module**.
See [build/package details](docs/BUILD.md#publish-source-modules-with-an-optional-native-tool).

## npm 3.10 apps: `.mz` → `.pkg` → launcher → window

```sh
mz app new counter --id in.crossberry.counter --label Counter
mz app build counter
mz app install counter/dist/counter-0.1.0.pkg
mz app open in.crossberry.counter
mz app home
```

The launcher lists installed apps by name and opens their web UI in a browser
window. Mozhi's `.pkg` app archive is a ZIP with a manifest, sources, and
SHA-256 file checksums—**not an Android APK**. It does not install on Android,
and is separate from the `.mz.pkg.zip` library/tool package format above.
See the [app guide](docs/APPS.md) and [counter example](examples/counter-app/).

## Tests

### Native 3.12 package core

After building the native CLI above:

```sh
cargo test --offline --locked --workspace --all-targets
python3 -B tests/universal312_test.py
python3 -B tests/native311_stdin_test.py
python3 -B tests/native311_docs_test.py
MOZHI_EXPECT_VERSION=3.12.0 python3 -B tests/native311_standalone_test.py
```

The inherited test filenames retain `native311` for compatibility. Standalone
strip tests need system binutils. The additional differential integration suite
requires a separately built interpreter reference; see the [test report](docs/UNIVERSAL_312_REPORT.md)
for setup, exact coverage and limitations.

### Older interpreter/npm tooling

```sh
make -C interpreter test
cargo test --manifest-path mozhi-fast/Cargo.toml
node --test tests/nxmirror.test.js tests/native_package.test.js
```

The main test target includes resolver and native-build tests. Full native
integration coverage requires the native build tools. Tests
for public HTTPS services also require working outbound connectivity.
The Node.js installer tests use local mocks and need no registry credentials.
See [testing guidance](docs/TESTING.md) and [build tests](docs/BUILD.md#tests).

