# MZX Binary Module System — Architecture Audit (Phase A)

Audited tree: `crossberry-in/mozhi` @ `721ea9d` (3.14.1), plus the
`crossberry-in/Mz-http` C server repository. Everything below was verified
by reading the actual source; nothing is assumed.

## 1. What already exists

### 1.1 Interpreter core (`interpreter/`)
- Build: `make` (C++17) produces `interpreter/build/mozhi` (version `3.14.1`).
- Object model (`include/object.h`): 17 value types. The two that matter for
  binary modules:
  - `OBJ_BUILTIN` = `{name, BuiltinFn fn}`; `fn` receives an `OBJ_ARRAY`
    holding the evaluated arguments and must return a newly owned `Object`
    (never `NULL`; `OBJ_ERROR` on failure).
  - `OBJ_MODULE` = `{name, Environment* env, pub_names[], strict_pub}` —
    a namespace whose members are looked up through a child environment.
  - `OBJ_NATIVE` = `{NativeDef* def, void* payload}` — resource-handle
    pattern used by the built-in `web` server (socket payload + method table).
- Errors are `OBJ_ERROR` values carrying a message string; they propagate
  up statement evaluation until the top level prints them.

### 1.2 Import system (`src/interpreter.cpp`, two sites)
- Forms: `import X`, `import alias from "Y"` (namespace import binds an
  `OBJ_MODULE` under `alias`).
- Precedence (verified, in order):
  1. project-local files `./X.mz`, `./src/X.mz`
  2. installed packages via `mz_pkg_resolve()` (see 1.3)
  3. native stdlib modules `math, json, fs, web, http, db, template, hash`
     (statically compiled registry in `src/modules/mz_native.cpp`)
  4. `PKG003` error ("package is not installed")
- Package import evaluation parses the entry file as Mozhi source and binds
  selected symbols or the whole module environment.
- `mz_pkg_resolve` also probes a hyphen/underscore-transposed alt name
  (`mz-http` ↔ `mz_http`), so `import mz_http` finds directory `mz-http`.

### 1.3 Package resolution (`src/mz_pkg.cpp`)
- A package = directory containing `mozhi.toml` (legacy `package.toml`
  accepted) with `name`/`version`/`entry`(or `main`) keys, parsed leniently
  (section headers ignored, first occurrence wins).
- Entry probing order: manifest `entry`/`main` → `src/mod.mz` → `src/main.mz`
  → `src/<name>.mz` → `<name>.mz` → `mod.mz`/`main.mz`/`index.mz`.
- `entry_path_ok()` **only accepts `.mz` / `.mozhi` extensions** — a `.mzx`
  entry is rejected today.
- Search roots (first match wins): `./.pkg/<name>`, `./.mozhi/pkg/<name>`,
  `nx_modules/` ancestors, `$MOZHI_PACKAGES`, `./.mozhi/packages`,
  `$MZ_LIB/pkg`, `$MZ_LIB`, `~/.mozhi/packages`, `~/.mozhi/pkg`.
- Anti-traversal: entry must be relative, no `..`, no backslashes, and
  `package_file_ok()` re-checks with `realpath` (symlink escape rejection).

### 1.4 Package manager (`src/mz_pkgman.cpp`, 2013 lines)
- Commands: `mz install/uninstall/update/list/search/info`, `mz pkg
  create|build|verify|inspect|info|list|clean`, `mz cache info|clean`.
- Install sources (`parse_source`): `github:<user>/<repo>[@tag|#ref]`,
  `git+https://…`, `https://…git`, local dirs, local `.tar.gz`. A leading
  `@user/repo` shorthand is **not** parsed today.
- Install mechanics: git via `execvp` (no shell), https-only remotes,
  shallow clone cache under `~/.mozhi/cache/git`, symlink-rejecting
  `copy_tree`, staging-dir + rename atomic installs, dependency recursion
  with cycle detection (PKG006) and source-conflict detection (PKG015).
  Package code/scripts are never executed.
- Registries: `pkg.json` per scope + legacy `installed.toml`; `mz pkg
  info/list` read them; uninstall removes the directory + record.
- Network precedent: the registry index refresh forks `curl -fsSL …` via
  `execvp` (no shell).
- `mz pkg build --format source` validates the package and writes
  `build/summary.toml` (name/version/entry/exports).
  `mz pkg build --format mzx` returns `BLD001` — *"library MZX artifact
  encoding ships in a later 3.14.0 alpha"* — i.e. **explicitly not implemented**.
- `mz pkg verify` checks manifest, `.mz` entry presence, source parseability
  (`PKG014` on parse errors), dependency presence (`PKG004`).
- Error codes relevant here: `PKG012` "mzx verification failed" already
  reserved in `include/mz_errors.h`; `BLD001` used by build.

### 1.5 Native modules (compiled-in only)
- `modules/mz_native.cpp`: `native_module_exists`/`native_module_create`
  switch over 8 built-in names; helpers `mz_arg_string/int/map/array`,
  `mz_errorf`, `mz_runtime_lock` (single runtime mutex used by HTTP worker
  threads).
- **No `dlopen`/`dlsym` anywhere in the tree.** `MOZHI_NATIVE` in the
  Makefile refers to the Rust compiler backend, unrelated to dynamic loading.

### 1.6 Existing MZX 2.0 container (`compiler/mzx/`, Rust)
- Standalone *program* artifact for the experimental native compiler:
  magic `MZX\0`, format version 2.0 (u16 LE), runtime ABI word, 96-byte
  header, manifest (name, entry `mozhi/entry.mzx`, profile
  `mozhi-native-scalar`, minimum runtime `3.12.0`), 64-byte artifact index
  (kind=1 *verified Mozhi MIR 1.0*), SHA-256 container checksum + payload
  digest, 16 MiB cap, deterministic byte-exact encoding.
- `decode()` **rejects everything except a verified scalar MIR program**:
  *"an artifact must be a legacy MIR, never a nested package, source,
  opaque native executable or foreign module"* (`compiler/mzx/src/package.rs`
  lines 112–114). Header text: *"Never extracts files or loads native
  modules."*
- Consumed only by the Rust CLI (`mz build --format mzx --mode portable`,
  `mz run`, `mz verify`, `mz inspect`); `tests/import_mzx_test.sh` skips
  those checks when the Rust binary is absent (never fakes them).

**Conclusion:** the existing MZX 2.0 format is a standalone-executable
container and by design cannot host importable library modules. A
backward-compatible **library module container** with a different magic is
required (per task §2: "If the existing MZX format cannot support module
imports, design a backward-compatible module container or ABI extension").

### 1.7 Hashing primitives
- `vendor/sha-rfc6234/` (RFC 6234 reference) exposes `SHA256Reset/Input/
  Result` — already compiled into the interpreter (used by the `hash`
  module). Reusable for container checksums and installer SHA-256
  verification without new dependencies.

### 1.8 Mz-http repository (`crossberry-in/Mz-http`)
- Self-contained C11 POSIX server core: `libmzhttp.a` with
  `mz_http_server_new(host, port)`, `mz_http_route(server, method, path,
  handler)`, `mz_http_server_run/stop/free`, `mz_http_response_text/set`,
  exact method+path routing, 1 MiB body cap, `Connection: close`.
- README states honestly: *C library core only, no Mozhi-facing adapter yet*;
  no fake claims of working imports. Makefile builds `build/hello` example.
- Separation from the core repo is explicit and will be preserved (adapter
  and release workflow live in Mz-http; the generic loader lives in mozhi).

## 2. Gaps to close (phases B–G)

| Gap | Phase |
| --- | --- |
| No dynamic module loading (no `dlopen`), no binary module ABI | B, C |
| No library MZX container (existing MZX 2.0 = program container only) | B |
| Manifest lacks `[release]`/`[build]`/`[mzx]`/`[exports]` sections; entry limited to `.mz` | D |
| Installer always clones full source; no artifact download, no SHA-256 verification, no binary-only mode | D |
| Import resolver never considers `.mzx` entries | C |
| No `@user/repo` install shorthand | D |
| No reusable release workflow for package repos | E |
| Mz-http has no Mozhi module adapter | F |
| No end-to-end binary module tests | G |

## 3. Design decisions (driven by the audit)

1. **New container magic `MZXL`** ("MZX library"), format version 1,
   module-ABI version 1, platform triple, embedded metadata (module name,
   version, declared exports) + embedded platform shared-library payload,
   SHA-256 of payload and of header+metadata, 64 MiB cap. Different magic
   keeps MZX 2.0 program artifacts untouched: their decoder still rejects
   `MZXL` with its normal "unsupported package format" error, and the
   library loader rejects `MZX\0` programs with a clear message instead of
   misinterpreting them.
2. **C ABI (v1)** between runtime and modules: an argument array of tagged
   `mz_value` cells (null/int/float/string/bool/array/map/error); runtime
   owns arguments (module must not free them; pointers valid only during
   the call); the module allocates its return value with its own allocator
   and releases it through its own exported `mz_value_free` — cross-language
   safe (host never frees module memory and vice versa). Required exports:
   `mz_module_init`, `mz_value_free`; optional: `mz_module_shutdown`.
   Duplicate initialization prevented by caching loaded modules per
   container path; `mz_module_shutdown` runs once at process exit.
3. **Security model**: container checksum verification before the payload is
   written to a private module cache (mode 0700, names derived from
   checksum-verified metadata, no traversal), ELF/Mach-O magic check,
   ABI + platform match required, `RTLD_NOW|RTLD_LOCAL`, no code execution
   at install/build/verify/inspect time (code runs only at `import`, the
   documented trust boundary, exactly like any shared library).
4. **Installer**: for git sources, fetch the manifest from
   `raw.githubusercontent.com` at the requested ref first; when
   `[release] enabled` with `install = "binary-only"`, download the artifact
   + `.sha256` sidecar from the GitHub release, verify the checksum and
   embedded identity, install exactly `mozhi.toml` + `<name>.mzx` +
   `metadata.json` (staged + renamed atomically). No fallback to source
   install. No scripts executed. Source and `both` modes keep the existing
   git path untouched.
5. **Import integration**: `mz_pkg_resolve` accepts `.mzx` entries (manifest
   entry wins; else probe `<name>.mzx` after all `.mz` probes — source
   packages keep priority), and the two interpreter import sites call the
   loader when the resolved entry is a container.

Phases B–G implement this incrementally with tests at every step;
`tests/mzx_module_test.sh` proves the end-to-end workflow against a real
compiled C artifact.
