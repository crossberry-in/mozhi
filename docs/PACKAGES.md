# Mozhi Packages

> **Version scope:** the app/web/package APIs on this page target the 3.10
> full-language CLI, not the experimental 3.11 native scalar runtime. For 3.11
> use the [native manual](native311/index.md): `mz run h.mz`, `mz build h.mz`,
> then `mz run h.mzx`; direct `./h` needs `mz build h.mz --standalone -o h`.
> See [variables](native311/variables.md) and [functions](native311/functions.md)
> for supported code syntax. NXC runtime publication is not installer publication.

The Mozhi package manager ships with the npm distribution (`@crossberryweb/mozhi`, commands `mozhi` / `mz`).

## Native package manager (3.14+, standalone `mz` binary)

Since 3.14.0 the standalone `mz` binary ships its own repository-native
package manager (this is the surface behind the release notes; the npm
launcher keeps routing to its own flows below). Fixes for the 3.14.0
PKG002 defect class are in **3.14.1**; see
[PKG002_ROOT_CAUSE.md](PKG002_ROOT_CAUSE.md).

```bash
mz install <source>...  [-g] [--force]      # aliases: mz i
mz uninstall <name>...
mz update <name>|--all                      # per-source cache invalidation
mz list [--available]                       # both scopes by default
mz search <query>                           # installed packages
mz info [name]                              # registry table / one package
mz pkg create|build|verify|inspect|info|list|clean
mz cache info|clean
```

Install scopes and registries:

| Scope | Destination | Registry |
| --- | --- | --- |
| default | `./.pkg/<name>/` | `./pkg.json` |
| `-g` | `~/.mozhi/packages/<name>/` (`$MOZHI_PACKAGES` overrides) | `~/.mozhi/pkg.json` (+ `~/.mozhi/installed.toml` mirror) |

Git sources are cloned shallowly into `~/.mozhi/cache/git/<key>/` (FNV-1a
of url+ref; the URL is recorded in a readable `.cache-url` marker). Every
install records the resolved **commit SHA** in the registry and in
`./mozhi.lock` (written when the project has a `mozhi.toml`).

### Manifest schema (`mozhi.toml`)

```toml
[package]
name = "random"              # required: lowercase letters, digits, '-', '_'
version = "0.1.0"            # required: semantic version (X[.Y[.Z]][-suffix])
description = "..."          # optional
main = "src/mod.mz"          # entry module — `entry` is accepted as an alias
type = "library"             # optional: library | executable

[dependencies]               # optional; resolved recursively, depth <= 16
other = ">=1.2.0"
```

Validation is strict and identical on install, update and `mz pkg verify`:
a missing or invalid `name`/`version`/`entry` is PKG002/PKG003 with the
exact file path in the message; `main` and `entry` are accepted as aliases
of each other; unknown `[package] type` values are rejected. The npm-era
lenient manifests (`name`/`version`/`entry` without sections) keep working
through the same parser.

### Cache repair and safe updates

A cache entry is used only when git can resolve its HEAD **and** the entry
is a non-bare clone with a checked-out worktree. Degraded states — a
partially initialized directory, an empty directory, a bare clone, a plain
snapshot without `.git`, even a regular file at the cache path — are
repaired by re-cloning **that entry only**; other cache entries and
installed packages are never touched. `mz update` invalidates only the
target source's own cache entry (it no longer deletes the whole cache) and
installs through the same staging + atomic-rename transaction, so a failed
update always preserves the previous installation. Registry metadata is
written only after the install transaction commits.

Regression tests: `tests/pkg_native_test.sh` (hermetic fixtures; set
`MOZHI_PKG_LIVE=1` to include the live `github:crossberry-in/Random`
scenarios).

## For users

```bash
mz install <name>                # from the registry (mozhi-registry.json)
mz install <name>@<tag>          # pin a release tag/version
mz install nx:<name>             # explicitly use NxMirror
mz install nx:<name>@1.2.0       # pin an exact NxMirror version
mz install @user/repo[@tag]      # from any Git repo's tagged releases
mz install ./pkg.mz.pkg.zip      # manual / offline install from a zip
mz install ./pkgdir              # from a local package directory
mz list / mz search / mz uninstall
```

Install destinations: `~/.mozhi/pkg/<name>/` (global, default) or
`./.mozhi/pkg/<name>/` (`--local`). Legacy single-file registry libs go to
`~/.mozhi/libs/`.

### Multiple registries (`mz i rg`, 3.16.1+)

`mz install <name>` resolves the default registry first, then every registry
added with the registry manager (`mz i rg add mozhi-cb/mzpkg`), then
NxMirror as the last resort. Registry manager commands, private-repo auth,
caching, error codes and the demo registry walkthrough live in
[REGISTRY_MANAGER.md](REGISTRY_MANAGER.md).

### Running remote files (`mz run <url>`, 3.16.1+)

`mz run "https://example.com/test.mzx"` streams a remote `.mz`/`.mzx` file
to a temp copy (chunked, constant memory, no size cap) and runs it with the
interpreter. See [REGISTRY_MANAGER.md](REGISTRY_MANAGER.md) for the details
and error codes.

## NxMirror packages

`mz install <name>` checks the existing Mozhi registry first. If the name
is absent, it uses NxMirror's public Mozhi resolver. Use `nx:<name>` to
select NxMirror explicitly, including when a name exists in both registries:

```bash
mz install nx:mytool
mz install nx:mytool@0.1.0 --local
```

No `nxc` installation or account is needed for public packages. NxMirror
packages install into the same `~/.mozhi/pkg/<name>/` (or
`./.mozhi/pkg/<name>/` with `--local`) layout as other `mz` packages:

```mozhi
import mytool
echo(mytool.hello())
```

The installer resolves `/api/registry/mz/resolve/<name>[/<version>]`, follows
the returned download URL, verifies the required archive SHA-256 and the
module SHA-256 when provided, and checks the manifest name and version
before replacing an installed copy. It accepts regular-file/directory
USTAR gzip archives; links, special files, extension headers, unsafe paths,
and duplicate file entries are rejected. Downloads are capped at 8 MiB,
expanded archives at 128 MiB, with at most 4096 entries and 64 MiB per file.
No package code or install scripts are executed.

Dependencies supplied by the resolver and declared in the manifest are
installed recursively from NxMirror into the same local/global destination;
`--no-deps` skips them. Manifest constraints are checked against the resolved
version; the installer fails rather than silently accepting an incompatible
version (it does not search older NxMirror versions for a range).
`mz list`, `mz pkg info <name>`, `mz pkg update <name>`, and `mz uninstall <name>`
work with global NxMirror installs. Updates retain the NxMirror source.

The default service is `https://nxmirror.netlify.app`. Set
`MOZHI_NXMIRROR_URL` to override its base URL (for a mirror or offline testing).
Existing GitHub, local ZIP/directory, and legacy single-file installs are
unchanged. A failed existing-registry download or integrity check is **not**
retried against NxMirror.

## For authors

```bash
mz pkg new mytool      # scaffold: package.toml, src/mod.mz, example, test,
                       # README, LICENSE, .gitattributes, release.yml workflow
mz pkg check           # verify structure
mz pkg zip             # build mytool.mz.pkg.zip
```

Push to GitHub and tag `v0.1.0` — the scaffolded
`.github/workflows/release.yml` builds the zip with `git archive` (CI excluded
via `export-ignore`) and attaches `<name>.mz.pkg.zip` to the release. Others
install with `mz install @<you>/mytool`, or get listed in the public registry
(`mozhi-doc/mozhi-registry.json`, version-controlled).

## Optional native executable in a package

With npm 3.10.0, a source package can include
`[package] binary = "dist/release/tool"`. Both public command names use the
same embedded compiler; authors do not install a second Mozhi executable.
A host C compiler (`cc`, or an executable path in `CC`) is required to build
the optional tool, but not to install a package or import its source.
`mz pkg build . --native` and `mz pkg publish . --native` explicitly compile
the tool before packaging/publishing. Installs restore its executable bit
without running it; imports still load the `.mz` library entry. Executables
are platform-specific, not importable machine-code modules.
See **[Native release builds](BUILD.md)** for the combined manifest,
requirements and current numeric-only compiler limits.

## Package import resolution

`import x` / `import a from "x"` resolve in order:

1. Native modules (`math`, `json`, `web`, `http`, `fs`, `db`, `template`)
2. Project-local `./.mozhi/pkg/<x>/`
3. `nx_modules/<x>/`, starting at the importing script/package directory
   and walking ancestors (nearest match wins), then the working directory
   and its ancestors
4. `$MZ_LIB/pkg/<x>/`, then `$MZ_LIB/<x>/` for custom install destinations
5. Global `~/.mozhi/pkg/<x>/`
6. Flat libs: `./.mozhi/libs/`, `~/.mozhi/libs/`, `./`, `./mozhi_modules/`, `./src/`
7. Registry cache + GitHub auto-download of single-file libs (legacy behavior)
8. IMPORT001: `package 'x' is not installed` with `mz install` help

Package directories must contain `mozhi.toml` or `package.toml`. The entry
is the manifest's `entry` or the first existing default: `src/mod.mz`,
`src/<name>.mz`, `<name>.mz`, `mod.mz`, `main.mz`, `index.mz`.

File-path imports (`import m from "../src/mod.mz"`) resolve against the running
script's directory first, so packages and tests work from any CWD.

## Using `nxc install` directly

The NxMirror CLI's default `nx_modules/` destination is recognized without
moving packages, setting `MZ_LIB`, or running `mz install` again:

```bash
nxc install alice/mytool
mz run main.mz
```

```mozhi
# main.mz — both forms expose package exports as module members
import mytool
echo(mytool.hello())

import tool from "mytool"
echo(tool.hello())
```

This expects `nx_modules/mytool/package.toml` and an entry such as
`nx_modules/mytool/src/mod.mz`. Owner names belong in the install command;
use the package name (or an alias) in Mozhi imports. Sibling packages
installed as dependencies in the same `nx_modules/` directory are found
automatically. For hyphenated names, use `import tool from "my-tool"`.
For custom destinations, use `nxc install alice/mytool -d vendor` and
`MZ_LIB="$PWD/vendor" mz run main.mz`.

Importing a package allows its code to execute; install only packages you
trust. It does **not** grant additional `fs` sandbox access. Manifest entry
paths must stay inside the package, including after resolving symlinks;
absolute/traversal entries and escaping symlinks are rejected. No arbitrary
folder becomes a package just because it is under `nx_modules/`.

## Tests

`tests/pkg_test.sh` (wired into `make test`) runs the full package lifecycle
offline against a mock registry + GitHub API (`tests/pkg_mock_server.py`) in a
sandboxed HOME: checks covering scaffold → verify → zip → install → import →
uninstall, registry/repo/tag/legacy install paths, and rejection of malformed
packages (missing manifest, missing name, name mismatch, zip-slip).

NxMirror launcher tests run independently of the C build and use a local mock
HTTP server (no external requests):

```bash
node --test tests/nxmirror.test.js
```

Resolver tests exercise bare/aliased imports, package-local helpers,
sibling dependencies, and native-module precedence end to end:

```bash
python3 tests/pkg_resolve_test.py
```
