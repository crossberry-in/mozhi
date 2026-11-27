# Mozhi Programming Language

<div align="center">

**A full-stack programming language with a native web platform.**

C interpreter · Rust bytecode VM and numeric native compiler · Mozhi libraries

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Version: 3.8.0](https://img.shields.io/badge/Version-3.8.0-green.svg)](CHANGELOG.md)
[![Runtime: C](https://img.shields.io/badge/Runtime-C-blue.svg)](interpreter/)

</div>

Mozhi runs `.mz` programs, serves web applications, manages source packages,
and packages browser-based apps. For compute-focused programs, its Rust
compiler can also produce a real native executable through a C compiler.

> **Release availability:** newly added NxMirror fallback, `nx_modules/`
> discovery, and configured native builds are implemented in this source
> checkout. Older published binaries may not include them. The version badge
> reflects the existing 3.8.0 release, not a new release of these changes.

## Quick start

Install the published CLI with **Node.js 22+**:

```sh
npm install -g @crossberryweb/mozhi
mz --version
```

The npm distribution provides both `mozhi` and its equivalent alias `mz`.
Node.js runs the launcher and package manager; `.mz` programs run in the
native interpreter.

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

To use the code in this checkout, see [Building from source](#building-from-source).

## Native web platform

The C interpreter includes HTTP routing, HTML templates, JSON, filesystem
operations, math, SQLite, and an HTTP client—without separate Node.js,
Python, or PHP application servers.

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

## Packages: `mz install` and NxMirror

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

## Native release builds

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

The native pipeline is **Mozhi → Rust front end → generated C → host C
compiler → machine-code executable**. It does not hide source inside an
interpreter launcher. Output paths must stay inside the project; failed
native compilations preserve the previous executable.

**Requirements:** `mozhi-fast` on `PATH` or `MOZHI_FAST_BIN` set to its path,
plus a C compiler (`CC` can select its executable). The built program does
not require Mozhi, Rust, or a compiler to run, but may require normal system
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

## Apps: `.mz` → `.pkg` → launcher → window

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

## Building from source

### Main C interpreter

Requires a C compiler, Make, SQLite development headers/library (for example,
`libsqlite3-dev` on Debian/Ubuntu), and pthreads. OpenSSL development files
are optional and enable HTTPS support.

```sh
make -C interpreter
./interpreter/build/mozhi run path/to/program.mz
```

The source build produces `interpreter/build/mozhi`; it does not install the
`mz` alias or the npm package manager. Source-built CLI commands can use
`mozhi` in place of `mz` where the C interpreter handles the command.

### Standalone Rust VM/native compiler

Requires a Rust toolchain. Use its **standalone** manifest, not the root
workspace of largely scaffolded crates:

```sh
cargo build --release --manifest-path mozhi-fast/Cargo.toml
export MOZHI_FAST_BIN="$PWD/mozhi-fast/target/release/mozhi-fast"

# Build the numeric example using this checkout's C CLI:
cd examples/native-cli
../../interpreter/build/mozhi build
./dist/release/native-demo
```

See [mozhi-fast/README.md](mozhi-fast/README.md) for bytecode usage and how
the older experimental JIT differs from the configured native build path.

## Tests

```sh
make -C interpreter test
cargo test --manifest-path mozhi-fast/Cargo.toml
node --test tests/nxmirror.test.js tests/native_package.test.js
```

The main test target includes resolver and native-build tests. Full native
integration coverage requires both built compilers and a C compiler. Tests
for public HTTPS services also require working outbound connectivity.
The Node.js installer tests use local mocks and need no registry credentials.
See [testing guidance](docs/TESTING.md) and [build tests](docs/BUILD.md#tests).

## Repository map

| Path | Role |
| --- | --- |
| [`interpreter/`](interpreter/) | Working C interpreter, project CLI, native web modules, diagnostics, package resolution |
| [`mozhi-fast/`](mozhi-fast/) | Standalone Rust bytecode VM, code generators, restricted native AOT compiler |
| [`npm/`](npm/) | Node.js `mozhi`/`mz` launcher, package manager, GitHub publishing, app lifecycle |
| [`std/`](std/), [`libs/`](libs/) | Mozhi-language libraries |
| [`examples/`](examples/) | Web, app, and numeric native-build examples |
| [`tests/`](tests/) | Mozhi, shell, Python, and Node.js tests |
| [`compiler/`](compiler/), [`runtime/`](runtime/) | Earlier Rust architecture; mostly scaffold crates, not the working C runtime |
| `cli/`, `package/`, `formatter/`, `linter/`, `language-server/`, `debugger/`, `repl/` | Mostly scaffolded Rust tooling, separate from the working C/Node.js CLI |
| [`editor/`](editor/), [`tools/`](tools/) | Editor/tooling integration scaffolds |
| [`bench/`](bench/) | Benchmark scripts and programs |
| [`docs/`](docs/) | CLI, web, package, app, native-build, and testing guides |

## License

[MIT](LICENSE)
