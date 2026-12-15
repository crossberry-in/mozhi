# @crossberryweb/mozhi — official npm distribution

> This page documents the **3.10 npm CLI**, not the NXC 3.11 native scalar runtime.
> Native 3.11 uses `mz build h.mz` / `mz run h.mzx`, or
> `mz build h.mz --standalone -o h` / `./h` for direct execution. MZX is not an
> OS executable. See the [native manual](../docs/native311/index.md),
> [variables](../docs/native311/variables.md) and [functions](../docs/native311/functions.md).
> NXC `admin/mozhi@3.11.0` publication does not imply npm 3.11 publication.

The [Mozhi](https://crossberry-in.github.io/mozhi-doc/) programming language,
delivered as pre-built native binaries through npm.

Installing this package gives you **two equivalent commands**:

```bash
mozhi run app.mz     # canonical command
mz run app.mz        # short alias — same binary, identical behavior
```

Both are installed by npm from the same launcher, so `mz` and `mozhi` are
always in sync: same version, same flags, same exit codes.

## Install or upgrade

```sh
npm install -g @crossberryweb/mozhi@latest
mozhi --version                    # Mozhi 3.10.0
mz --version                       # Mozhi 3.10.0
```

Use `@crossberryweb/mozhi@3.10.0` instead of `@latest` to pin this release.

## Requirements

- **Node.js ≥ 22** — any currently supported release line: 22.x (Maintenance
  LTS), 24.x (LTS) or 26.x (Current). Node.js 14, 16, 18 and 20 have reached
  end of life and are no longer supported; on those lines the launcher still
  works (it only uses `child_process`, `fs` and `path`) but prints a one-time
  end-of-life notice. The launcher starts the included Mozhi runtime.
- **Linux x64 or ARM64** for the bundled executables.
- **Only for native builds:** a host C compiler (`cc`, or an executable path
  in `CC`) and its development/linker libraries. Interpreted programs do not
  need these tools. Rust is needed only to build Mozhi itself from source.

## New in 3.10.0

- The internal compiler is linked into the Linux x64/ARM64 Mozhi executable.
  Use `mozhi build` or `mz build`; there is no separate Mozhi compiler to
  install. The old `MOZHI_FAST_BIN` setting is ignored by the public CLI.
- A single `[build] mode` chooses `"interpreter"` (default) or `"native"`;
  `output` and `release` configure the artifact path and optimization level.
- Runtime optimizations and verified regression/benchmark tooling are
  included. Performance depends on workload; no fixed runtime is promised.

### Native build example

In a new directory with `main.mz` containing `echo(6 * 7)`:

```sh
mozhi build --mode native --release -o dist/release/tool
./dist/release/tool                 # 42
mz build --mode native --debug -o debug/tool
```

For project configuration, see the
[build guide](https://github.com/crossberry-in/mozhi/blob/arena/5489fe5b-mozhi/docs/BUILD.md).

### Retained from 3.9.0

- NxMirror fallback for `mz install <name>`, with explicit
  `mz install nx:<name>[@version]` selection.
- Interpreter imports from `nx_modules/`, including sibling dependencies
  installed by `nxc install`.
- `mz pkg build/publish --native` for optional manifest-declared executables
  alongside importable source. Installation never builds or executes tools.

The older 3.9.0 npm artifact is immutable and does not contain the integrated
compiler. Upgrade to 3.10.0 or later to avoid a separate compiler dependency.

Native compilation supports numeric functions/control flow and literal
printing, not imports, web modules or the full dynamic type system. It uses
C `double`; it does not guarantee exact 64-bit integers or a fixed runtime.
Executables are host-specific, and source remains required for package
imports. See [native build documentation](https://github.com/crossberry-in/mozhi/blob/arena/5489fe5b-mozhi/docs/BUILD.md).

The npm build includes the app scaffold's nested templates and icon assets.
Both bundled interpreters report 3.10.0 and are statically linked Linux
executables for x86-64 and ARM64. These builds do not include OpenSSL;
the interpreter's native HTTPS client needs an OpenSSL-enabled build.
Node.js package-manager HTTPS requests are unaffected.

## Package manager

The launcher now includes a package manager — no interpreter required:

```bash
mz install strings                  # from the Mozhi registry (version-controlled JSON)
mz install datetime@v1.0.0          # a specific release tag
mz install @user/repo               # from any Git repo's tagged releases
mz install @user/repo@v0.2.0        # ... pinned to a tag
mz install ./tool.mz.pkg.zip        # manual/offline install from a package zip
mz install ./mytool                 # from a local package directory
mz list                             # installed packages + origins
mz search web                       # search the registry
mz uninstall strings
```

Packages are verified before every install (`package.toml` manifest + entry
module, traversal-safe extraction) and resolve automatically at `import`:

```mozhi
import strings
echo(strings.reverse("Mozhi"))
```

Create your own package — complete with a GitHub Actions workflow that
attaches `<name>.mz.pkg.zip` to the release whenever you push a `v*` tag:

```bash
mz pkg new mytool
```

Full guide: https://crossberry-in.github.io/mozhi-doc/packages.html

## Registries — `mz i rg` (multi-registry manager)

Since 3.16.1 the launcher manages **multiple package registries**. Add a
GitHub-hosted registry, a plain URL, or a local directory:

```bash
mz i rg                          # help + configured registries
mz i rg add mozhi-cb/mzpkg       # GitHub-hosted demo registry
mz add rg <user>/<repo>          # same as `mz i rg add`
mz rg list                       # registries + cache state
mz i rg search Random            # search across all registries
mz install Random                # installs from the registry's release tag
mz uninstall Random
mz i rg update                   # refresh manifest caches (offline fallback)
mz i rg remove mzpkg             # safe removal (refuses while packages installed)
```

Registry manifests live in `mozhi-registry.json` at the repo root (or
`--path sub/dir`). Entries can point at release tags (`repo` + `tag`, with
`checksums-sha256.txt` verification) or at files **inside the registry
itself** (`"source": "pkgs/hello/mod.mz"` — registry-relative packages).
Private registries authenticate with `$GITHUB_TOKEN` (or
`~/.mozhi/auth.json`, chmod 600); tokens are never stored in any repository
or printed. Config persists in `~/.mozhi/registries.json` (0600); manifests
are cached under `~/.mozhi/cache/registries/` so installs keep working
offline. Failures carry `mz: error RGxxxx:` codes with remediation hints.
Docs: [docs/REGISTRY_MANAGER.md](../docs/REGISTRY_MANAGER.md).

## Run remote files — `mz run <url>`

```bash
mz run "https://raw.githubusercontent.com/mozhi-cb/mzpkg/main/demo/hello.mz"
mz run "https://example.com/test.mzx"
```

`mz run` with an http(s) URL streams the remote `.mz`/`.mzx` file to a
private temp copy (chunked writes — constant memory, **no size cap**) and
runs it with the interpreter, then removes the copy. Every run prints what
it fetched; local files keep the plain passthrough.

## Apps

The launcher also implements the **app platform** — write app code in
`.mz`, build a `.pkg` release, install it, open it in a full window
(like Kotlin → APK, with Mozhi's own tools):

```bash
mz app new counter --id in.crossberry.counter --label Counter
mz app build counter                            # → dist/counter-0.1.0.pkg
mz app install counter/dist/counter-0.1.0.pkg   # → ~/.mozhi/apps/<id>/
mz app list                                     # launcher entries
mz app open in.crossberry.counter               # full app window
mz app home                                     # launcher home screen
mz app uninstall in.crossberry.counter
```

Full guide: [Mozhi Apps](https://crossberry-in.github.io/mozhi-doc/apps.html). The `.pkg` format is not an Android APK.

## Diagnostics and native modules

- **Precise error diagnostics**: every error carries a stable code
  (`LEX001`, `PARSE002`, `NAME001`, ...), a caret span under the exact
  token, a suggested fix, and a link to its documentation page.
- **Free AI Diagnosis** (opt-in for scripts, automatic in interactive
  terminals): an anonymous, keyless service explains the error — no API
  key, no account, no payment. Disable with `--no-ai` or `MOZHI_NO_AI=1`.
  Failure of the service never affects the local diagnosis or exit code.
- **Machine-readable output**: `mozhi --json run app.mz` emits
  `mozhi.diagnostics.v1` JSON to stderr (codes, spans, docs URLs).
- Native modules: `web` (HTTP server), `json`, `fs` (sandboxed),
  `db` (SQLite), `math`, `template`, `http` client.

## Usage

```bash
mozhi run app.mz     # run a script (plain: mozhi app.mz)
mz run app.mz        # identical
mozhi new myapp      # scaffold a project (web | minimal)
mozhi dev            # auto-reload dev server
mozhi test tests/    # run *.test.mz suites
mozhi lint src/      # parse checks with error codes
```

## Platform support

Bundled binaries are fully static musl builds with SQLite vendored, for
glibc-based Linux distributions and Alpine:

- `linux-x86_64`
- `linux-arm64`

macOS and Windows binaries are **not** bundled in this npm package. Consult
[platform installation instructions](https://crossberry-in.github.io/mozhi-doc/)
for other distributions. Legacy macOS/Windows raw-release paths remain
source-only; do not assume their native-build support matches this npm
release. Android/Termux also needs a compatible Node/toolchain environment;
static Linux binaries alone do not establish support for every environment.

## Diagnostics & AI Diagnosis

```text
error[LEX001]: illegal character in source
  --> app.mz:1:14
 1 | echo(string(5 ^ 3))
   |              ^
reason: the character '^' is not part of the Mozhi language
help:   exponentiation is written with '**' in Mozhi, e.g. 5 ** 3
docs:   https://crossberry-in.github.io/mozhi-doc/errors/LEX001
```

Every `docs:` URL is a real page in the official error reference.
See `mozhi help` for all output flags (`--json`, `--no-color`,
`--verbose`, `--no-ai`, `--ai`).

## Links

- Documentation: https://crossberry-in.github.io/mozhi-doc/
- Error code reference: https://crossberry-in.github.io/mozhi-doc/errors/
