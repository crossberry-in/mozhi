# MZX Library Modules — binary packages for Mozhi

Mozhi packages can be compiled in any language (C, C++, Rust, Go,
assembly — anything that produces a platform shared library) and
distributed as verified `.mzx` binary artifacts. Users install and
import them without any compiler toolchain:

```sh
mz install @crossberry-in/Mz-http
```

```rust
import mz_http

let app = mz_http.create_server(8080)
mz_http.get(app, "/", "Hello from Mozhi")
mz_http.get(app, "/health", "OK")
mz_http.listen(app)
```

This document describes the container format, the module ABI, the
manifest configuration, the release workflow, the installer, and the
security model. The architecture audit that led to this design is in
[MZX_ARCHITECTURE_AUDIT.md](MZX_ARCHITECTURE_AUDIT.md).

> Worked example repository: `crossberry-in/Mz-http` (C HTTP server as
> an MZX module). Minimal C fixture: `tests/fixtures/mzx-hello-mod/`.

## 1. Architecture

```
┌─────────────────────────────────────────────────────────────┐
│ package repo (any language)                                 │
│   src/*.c | *.rs | *.go  →  compiler  →  build/<name>.so    │
│   mozhi.toml ([release]/[build]/[mzx]/[mzx.exports])        │
└──────────────┬──────────────────────────────────────────────┘
               │ mz pkg build --format mzx      (never runs code)
               ▼
   build/<name>.mzx  ── MZXL container ──┐
               │  GitHub Release + .sha256 sidecar
               ▼                         │
┌────────────────────────────────────┐   │
│ user: mz install @user/repo@v1.0.0 │   │
│  1. fetch manifest (raw.github)    │   │
│  2. download artifact + sidecar    │   │
│  3. verify SHA-256 + container +   │   │
│     identity + platform            │   │
│  4. install exactly:               │   │
│     mozhi.toml <name>.mzx          │   │
│     metadata.json                  │   │
└──────────────┬─────────────────────┘   │
               │ import <module>         │
               ▼                         ▼
   loader: container → 0700 module cache → dlopen(RTLD_NOW|RTLD_LOCAL)
           → mz_module_init() → exports bound as OBJ_BUILTIN members
```

Two distinct artifact formats exist and never collide:

| | MZX 2.0 (`MZX\0`) | MZXL 1 (`MZXL`) |
| --- | --- | --- |
| Purpose | standalone *executable* program | importable *library module* |
| Producer | Rust compiler (`mz build --format mzx`) | `mz pkg build --format mzx` |
| Payload | verified scalar MIR 1.0 | platform shared library |
| Execution | `mz run` / native runtime | `dlopen` at `import` time |
| Cross-loading | rejected with a clear message | rejected with a clear message |

## 2. Container format (MZXL version 1)

Little-endian; all sizes are bytes.

```
0    4   magic "MZXL"
4    2   format version (= 1)
6    2   module ABI version (= 1)
8    4   header size (= 160)
12   24  platform triple, NUL-padded ("linux-x86_64", "darwin-arm64", ...)
36   8   total file size
44   8   metadata offset (= header size)
52   4   metadata size (JSON, <= 64 KiB)
56   8   payload offset (= metadata offset + metadata size)
64   8   payload size (<= 64 MiB)
72   32  SHA-256(payload)
104  32  SHA-256([0,104) ++ [136,total))     container checksum
136  24  reserved (must be zero)
160  ..  metadata JSON
..   ..  payload (the shared library)
```

Metadata JSON:

```json
{"name":"mz-http","version":"1.0.0","module":"mz_http",
 "exports":[{"name":"create_server","arity":1},...]}
```

- `name` is the package identity and must equal the manifest
  `[package] name`; `module` is the import-facing name
  (`[mzx] module`).
- `exports` is the *declared* table (for `mz pkg inspect`); the
  authoritative table comes from `mz_module_init()` at load time.
- The loader verifies both checksums, the platform, and the ABI before
  anything is written to disk or executed.

## 3. Module ABI (version 1)

`interpreter/include/mzx_abi.h` is the complete contract (dependency-
free, C linkage). A module is a shared library exporting:

| Symbol | Required | Purpose |
| --- | --- | --- |
| `mz_module_init` | yes | returns a static `mz_module_desc` (name, version, ABI, export table) |
| `mz_value_free` | yes | frees a value tree the module allocated (its own allocator) |
| `mz_module_shutdown` | no | called once at process exit |

Values cross the boundary as `mz_value` cells:

| mz_type | Mozhi type | payload |
| --- | --- | --- |
| `MZ_VALUE_NULL` | `null` | — |
| `MZ_VALUE_INT` | int (64-bit) | `as.i` |
| `MZ_VALUE_FLOAT` | float | `as.f` |
| `MZ_VALUE_STRING` | string (UTF-8, NUL-terminated) | `as.s.ptr`, `as.s.len` |
| `MZ_VALUE_BOOL` | boolean | `as.b` |
| `MZ_VALUE_ARRAY` | array | `as.a.items`, `as.a.count` |
| `MZ_VALUE_MAP` | map (insertion order, unique keys) | `as.m.keys/values/count` |
| `MZ_VALUE_ERROR` | error | `as.e.message` |

Ownership rules (enforced by convention; violation = crash):

1. **Arguments belong to the runtime.** The module must not free
   argument values and must not retain pointers into them after its
   export returns.
2. **Return values belong to the module.** Allocate them with the
   module's own allocator; the runtime deep-copies the tree into Mozhi
   objects and then calls the module's `mz_value_free` on the root.
3. Errors are returned as `MZ_VALUE_ERROR` and propagate like any
   Mozhi runtime error.
4. Functions, classes, native handles and modules do not cross the v1
   ABI; stateful resources are modeled as integer handles (see the
   Mz-http adapter).

C authors get ready-made constructors in
`docs/templates/mzx_value_helpers.c` (copy it into your project).
Rust authors bind `mzx_abi.h` with `bindgen` and build a `cdylib`;
Go authors use `-buildmode=c-shared` with cgo.

### 3.1 Module ABI version 2 — dynamic Mozhi callbacks

ABI v2 adds a module→host call direction: a Mozhi function can be
handed to an export and invoked later (per HTTP request, per timer
tick, ...). The full design is `docs/MZX_ABI_V2.md`; the short form:

- `mz_module_init2(const mz_host_api* host)` (optional, preferred by
  the loader when present) receives the host API; the module returns
  its descriptor with `abi = MZX_ABI_LATEST` (2) to bind as v2, or
  `abi = MZX_ABI_VERSION` (1) to downgrade to the plain v1 binding.
  `MZX_ABI_VERSION` is frozen at 1 — a rebuilt v1 module still reports
  1 and old runtimes keep loading it.
- Passing a Mozhi function to an export of a v2-bound module converts
  it to `MZ_VALUE_CALLBACK` (an opaque 64-bit handle in `as.i`, type 8;
  never sent to v1 bindings). Only DIRECT arguments convert; a function
  nested inside an array/map is rejected with a clear message.
- `host->callback_invoke(handle, args, ctx, errbuf, errlen)` runs the
  Mozhi callback serialized under the runtime lock (owner-thread
  recursive — nested export→callback chains on one thread are safe).
  It takes ownership of the host-allocated `args` array and `ctx`
  value, and returns a host-allocated value: the handler's result
  converted, or `MZ_VALUE_ERROR` when the handler failed. NULL +
  errbuf only for host-side misuse (unknown/released handle).
- `host->value_*` constructors allocate HOST memory; free trees with
  `host->value_free` — never with the module's `mz_value_free`
  (separate allocators, no cross-freeing).
- `host->callback_release(handle)` frees a callback (deferred while an
  invocation is in flight); unreleased handles are swept at process
  exit after `mz_module_shutdown`.
- `host->request_begin/request_end` bracket per-request scopes.
- Optional `unsigned mz_module_capabilities(void)` reports intent
  (`MZX_CAP_CALLBACKS`); recorded by the loader, shown by
  `mz pkg inspect`.
- Manifest: `[mzx] abi = "2"` stamps the container; the header field is
  informational — the loader binds by the descriptor. A v2 module on a
  pre-3.16 runtime fails with PKG013 "update Mozhi" (actionable), and a
  container stamped newer than the runtime's ABI is rejected at
  verify/install/import.

Reference implementation: the Mz-http module (`on_request` — dynamic
per-request Mozhi handlers with HTTP 500 on callback failure).

## 4. Manifest configuration (mozhi.toml)

```toml
[package]
name = "mz-http"            # package identity (dirs, registries)
version = "1.0.0"
description = "..."
type = "library"

[release]
enabled = true              # binary release active
format = "mzx"              # only "mzx" is supported
artifact = "mz-http.mzx"    # default asset filename (single-artifact releases)
install = "binary-only"     # "binary-only" | "source" | "both"
exclude_source = true       # binary installs must not carry sources

[release.platforms]         # per-platform artifacts (3.15.1+) —
linux-x86_64 = "mz-http-linux-x86_64.mzx"     # 'mz install' picks the
linux-aarch64 = "mz-http-linux-aarch64.mzx"   # entry for THIS machine

[build]
language = "c"              # c | cpp | rust | go (single-command build)
workflow = ".github/workflows/release.yml"   # optional CI pin
# — c / cpp —
sources = ["module/*.c"]    # files or single-'*' globs (sorted)
include = ["sdk/include"]   # -I directories (ship mzx_abi.h here)
cc = "gcc"                  # optional compiler override
flags = ["-DFOO=1"]         # extra toolchain flags
# — rust —
manifest = "Cargo.toml"     # cargo build --release (cdylib)
# — go —
# go build -buildmode=c-shared runs against the package directory
# — any other toolchain (python, zig, fortran, ...) —
build_command = ["bash", "-c", "... compile ... -o build/x.so"]
output = "build/x.so"       # artifact override (default build/<name>.so)

[mzx]
module = "mz_http"          # import-facing name (no hyphens)
abi = "1"

[mzx.exports]               # declared exports (container metadata)
create_server = 1
get = 3
route_count = 1
round_trip = "variadic"     # any argument count
```

Modes:

- `install = "binary-only"` — installing from GitHub never falls back
  to a source checkout; a missing/incompatible artifact is a hard
  error (PKG012/013).
- `install = "source"` — the manifest is inert; the classic git
  source install runs.
- `install = "both"` — prefer the release artifact; if it is missing
  or rejected, fall back to the source install with a warning.

## 5. Building a container locally (single command)

With a `[build]` section the whole pipeline is one command — the
toolchain compiles your sources and the runtime wraps the result:

```sh
mz pkg build --format mzx .
# compiled: [build] language c (single-command build)
# pkg build: mz-http 1.0.0 — MZX library container written
```

Details:

- supported languages: `c`, `cpp` (built with `c++ -std=c++17`),
  `rust` (`cargo build --release`, the cdylib is picked from
  `target/release/`) and `go` (`go build -buildmode=c-shared`). Any
  other toolchain — including Python-driven builds — uses an explicit
  `build_command = [ ... ]` argv (no shell involved).
- Blood is recognized by the release workflow, but it is **not** treated as a
  direct MZX shared-library backend. Blood is early pre-alpha and its documented
  native/WASM outputs do not establish the MZX ABI v1 contract. A Blood package
  must provide an explicit `build_command` that compiles its `.blood` code and
  links a native adapter implementing `mz_module_init` and `mz_value_free`; the
  final output must be a real ELF/Mach-O shared library. Never rename a Blood
  executable or WASM file to `.so`/`.mzx`.
  In the reusable GitHub Actions workflow, pass the matching `build_command` input;
  that command runs after the Blood toolchain is installed and must leave
  `build/<package-name>.so` for the normal Mozhi MZX verification steps.
- `sources` accepts single-star globs (`module/*.c`), matched in
  sorted order; `include` entries become `-I` flags; both resolve
  relative to the package directory. Absolute paths are rejected at
  manifest parse time; `[build] output` must stay inside the package.
- the toolchain runs via execvp (never a shell) with the package
  directory as its working directory, and only from the explicit
  `mz pkg build` developer command — installation never compiles
  anything.
- an existing `build/<name>.so` is reused as-is; pass `--rebuild` to
  force recompilation.
- the produced file must be an ELF/Mach-O shared library (checked
  before wrapping); the written container is re-verified.

Manual two-step (works without any `[build]` section):

```sh
# 1. compile your sources into build/<name>.so (your toolchain, your flags)
cc -shared -fPIC -O2 -Iinclude \
   module/mz_http_module.c src/mz_http.c docs/templates/mzx_value_helpers.c \
   -o build/mz-http.so

# 2. wrap it (validates [release]/[mzx]; never executes module code)
mz pkg build --format mzx .
```

`pkg build --format mzx` re-reads the written container and refuses to
leave a broken artifact behind.

## 6. GitHub Actions release

Two supported shapes; both build a native x86_64 AND arm64 leg and
publish one artifact per platform.

**Self-contained pipeline (recommended).** GitHub cannot resolve a
reusable-workflow call into a private repo, and `crossberry-in/mozhi`
is private — the reusable call fails with a zero-job run. The
reference implementation lives in `crossberry-in/Mz-http`
(`.github/workflows/release.yml`, upstream v1.0.2 shipped with it):
release tools vendored into the package repo (`tools/`), module
compiled against the vendored `sdk/include/mzx_abi.h`, and each leg
downloads the checksum-verified prebuilt interpreter for its native
architecture from the public mozhi-doc releases. No Mozhi checkout,
no secrets.

**Reusable workflow** (becomes usable for other repos once the
runtime repo is public, or for repos inside its org with access):

```yaml
jobs:
  build-and-release:
    uses: crossberry-in/mozhi/.github/workflows/mzx-release.yml@main
    with:
      package_dir: "."
      build_command: "make module-so"
      test_command: "MOZHI_BIN=$PWD/mozhi-runtime/interpreter/build/mozhi bash tests/module_test.sh"
      smoke_import: |
        import mz_http
        echo(mz_http.version())
      mozhi_ref: "main"
    permissions:
      contents: write
```

Pipeline stages (release job runs only if every build step passed):

1. checkout; validate `mozhi.toml` (`scripts/mzx_release_tools.py`,
   including `v1.0.0` tag ↔ manifest version agreement)
2. detect `[build] language` and install toolchains (gcc preinstalled;
   Rust/Go via actions)
3. compile → `build/<name>.so`
4. build the Mozhi runtime; `mz pkg build --format mzx`
5. `mz pkg verify` + `inspect` (no code execution)
6. binary-only install + source-leak check; run `test_command` and the
   `smoke_import` program against the installed module
7. `sha256sum` sidecar; `release-manifest.json` (version, ABI,
   platform, artifact, checksum)
8. publish the GitHub Release with `.mzx` + `.sha256` + manifest

Permissions are least-privilege: the build job only reads; only the
release job gets `contents: write`. Tags must look like `v1.0.0`,
`v1.1.0`, `v2.0.0`, ... and match the manifest version.

## 7. Binary-only installation

```sh
mz install @user/repo              # latest GitHub release
mz install @user/repo@v1.0.0       # pinned tag
mz install github:user/repo@v1.0.0 # same, long form
```

What the installer does (in order, before any clone):

1. fetch `mozhi.toml` from `raw.githubusercontent.com` at the requested
   ref (HEAD → latest release when unpinned)
2. if `[release]` is not enabled / `install = "source"` → the classic
   source install runs (fully unchanged behavior)
3. resolve the release tag (pinned, or `releases/latest`)
4. download `<artifact>` + `<artifact>.sha256` from the release
5. verify the SHA-256 sidecar (PKG016 on mismatch)
6. verify the container (PKG012), its identity against the manifest
   (PKG002) and the platform (PKG013) — no code is executed
7. install atomically (staging + rename) exactly:
   `mozhi.toml`, `<name>.mzx`, `metadata.json`
8. register in the usual `pkg.json` / `installed.toml` records;
   `mz uninstall`, `mz list`, `mz info` work as with source packages

Set `MOZHI_GITHUB_TOKEN` (or `GITHUB_TOKEN`) to raise API rate limits;
the token is passed to curl through a 0600 header file and never
appears in argv or logs. Installation scripts are never executed; no
source code, headers or build files are ever installed in binary-only
mode.

Import resolution treats the container as the package entry:

- manifest `entry` may point at a `.mzx` (the installer writes this)
- otherwise the resolver probes `<name>.mzx` after all `.mz` probes
  (source entries keep priority — backward compatible)
- `import mz_http` resolves the `mz-http` package directory
  (underscore/hyphen equivalence, both directions)
- `import h from "mz-http"` binds the module under `h`

The first `import` initializes the module once per process (duplicate
imports share the instance; `mz_module_shutdown` runs at exit).

## 8. Platform compatibility

Containers record the platform triple (`linux-x86_64`, `linux-aarch64`,
`darwin-arm64`, `windows-x86_64`, ...). Installers and the loader
reject foreign-platform artifacts with PKG013. The payload magic is
checked against the platform (ELF on Linux, Mach-O on macOS) before it
is ever written to the module cache.

### Multi-platform releases (3.15.1+)

Publish one artifact per platform and list them in `mozhi.toml`; the
installer picks the entry for the running machine automatically — an
aarch64 user gets the aarch64 build, never the x86_64 one:

```toml
[release.platforms]
linux-x86_64  = "mz-http-linux-x86_64.mzx"
linux-aarch64 = "mz-http-linux-aarch64.mzx"
```

Both the flat table and `[release.platforms.<triple>]` subtables with
`artifact = "..."` are accepted (max 32 entries; duplicates and invalid
triples are PKG002). The plain `[release] artifact` stays the fallback
for single-artifact releases. Rules the installer enforces:

- the entry matching `mzx_platform_id()` wins; without one the default
  artifact is tried (3.15.0 compatibility);
- a platforms table with NO entry for this machine and no default
  artifact aborts BEFORE any download — PKG013 lists exactly what is
  published and how the maintainer fixes it;
- a downloaded container is still platform-verified at install time
  (the container header is the ground truth, never the manifest).

Producing the artifacts: `mz pkg build --format mzx` writes the
container under the `[release.platforms]` name of the building machine,
and the reusable `mzx-release.yml` workflow builds BOTH `ubuntu-latest`
and `ubuntu-24.04-arm` legs natively (per-platform `.sha256` sidecars,
merged `release-manifest.json`). Two legs that would publish the same
filename fail the release. For manual cross builds, `MOZHI_MZX_PLATFORM`
stamps the container's platform metadata — the payload must really
target that platform: the container layer cross-checks the payload's
binary format AND machine architecture against the stamped triple, so
a lie (an x86_64 payload stamped `linux-aarch64`) is rejected with
PKG012 by `pkg build`, `pkg verify`, `pkg inspect`, install and import
— the broken artifact is never left behind, let alone executed.

## 9. Security

- **Verify everything before execution.** SHA-256 sidecar → container
  checksums → payload checksum → identity → platform → ABI. Any
  failure aborts the install or import with a specific error code.
- **No code runs at build/verify/inspect/install time.** Module code
  executes only when a Mozhi program imports it — the same trust
  boundary as any shared library on the system.
- **No installation scripts.** Nothing from a package is ever executed
  by the installer (no hooks, no build scripts).
- **No fallback in binary-only mode.** A missing or incompatible
  artifact is a hard error.
- **Private module cache.** Payloads are materialized into
  `$MOZHI_HOME/module-cache/<hash8>-<name>-<version>/` with 0700/0600
  permissions, O_EXCL writes, names derived from checksum-verified
  metadata (no traversal).
- **dlopen hygiene**: `RTLD_NOW | RTLD_LOCAL`, required symbols
  resolved up-front, descriptor sanity-checked (ABI, identity, export
  count/charset) before binding.
- **Native code is machine code.** It runs with the privileges of the
  mozhi process and cannot be sandboxed by the runtime. Only install
  containers from sources you trust; the checksums protect against
  corruption and tampering in transit, not against a malicious
  publisher.
- **Path safety everywhere**: artifact names are charset-checked,
  entries cannot escape their package (`realpath` boundary checks).

## 10. Troubleshooting

| Error | Meaning | Fix |
| --- | --- | --- |
| `PKG002` | manifest invalid, or artifact/manifest identity mismatch | check `[release]`/`[mzx]` sections and versions |
| `PKG005` | release tag not found | publish the release, or pin `@vX.Y.Z`; set `GITHUB_TOKEN` for rate limits |
| `PKG008` | already installed | `mz update <name>` or `--force` |
| `PKG012` | container/payload checksum or magic failure | re-download; compare the sidecar |
| `PKG013` | ABI or platform mismatch | install an artifact built for your platform / update Mozhi |
| `PKG014` | not an MZX module (`mz_module_init`/`mz_value_free` missing) | rebuild with `mzx_abi.h` v1 |
| `PKG016` | SHA-256 sidecar mismatch | the download is corrupted/tampered — do not install |
| `MZX 2.0 program artifact` error | the file is a standalone program, not a library module | importable modules use the MZXL format (`mz pkg build --format mzx`) |
| import fails after uninstall | expected | reinstall |

## 11. Migration from source packages

- Existing source packages keep working byte-for-byte: same manifests,
  same install, same imports. The resolver probes `.mzx` entries only
  after all `.mz` probes fail, and only when the manifest opts in via
  `[release]`.
- To turn a source package into a binary module: keep the source
  package (it can still install), add `[release]`/`[build]`/`[mzx]`,
  implement the ABI in `module/`, and add the release workflow. With
  `install = "both"`, users get the binary when available and source
  otherwise.
- The existing MZX 2.0 standalone toolchain is untouched; its artifacts
  are explicitly rejected as library modules (and vice versa).
