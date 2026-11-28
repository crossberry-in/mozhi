# Mozhi Programming Language

<div align="center">

**A full-stack programming language with a native web platform.**

Mozhi language · CLI · web platform · packages · apps

</div>

Mozhi runs `.mz` programs, serves web applications, manages packages, and builds installable app bundles. It includes a command-line workflow for development, testing, and distribution.

> **3.11 native development:** an opt-in Rust `mz` now implements experimental
> typed MIR/MZX, lazy native JIT, shared hosting and embedded standalone execution.
> It is **not a complete 3.11.0 release or full-language replacement**. The
> published 3.10.0 package is unchanged. See [native development status and commands](docs/NATIVE_311.md).

> **npm release 3.10.0:** one public CLI (`mozhi` / `mz`), with native
> compilation integrated internally. No separate Mozhi compiler installation
> is needed. A host C compiler is still required for native builds, which
> support the numeric subset documented below.

## Quick start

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


## Native web platform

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

## Tests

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
