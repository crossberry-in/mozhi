# Package Manager — 3.14.0 Implementation Status

Status: **implemented (M1 + M2), honestly scoped**. Everything described
here as implemented is covered by `tests/pkg_manager_test.py` (32 checks,
temporary local Git repositories, no network required) and
`tests/pkg_resolve_test.py` (23 checks). Everything described as planned
is **not implemented** and must not be presented as working.

## Implemented in 3.14.0

| Area | Detail |
| --- | --- |
| CLI surface | `mz install <source>...` (alias `mz i`), `mz uninstall <name>...`, `mz update <name>\|--all`, `mz list [--available]`, `mz search <query>`, `mz info [name]`, `mz pkg create/build/verify/inspect/info/list/clean`, `mz cache info/clean` |
| Install scopes | default (no flag): `<cwd>/.pkg/<name>/` with the project registry `<cwd>/pkg.json`; `-g` / `--global`: `$MOZHI_PACKAGES` or `~/.mozhi/packages/<name>/` with the global registry `~/.mozhi/pkg.json` (legacy `~/.mozhi/installed.toml` kept in sync); `--root DIR` installs into a custom directory (registered in `./pkg.json`) |
| pkg.json registry | written automatically on every install/uninstall/update; records name, version, source, repo, ref, commit and install time per package; `mz pkg info` (no name) prints the registry summary (`NAME VERSION SCOPE SOURCE`), `mz pkg info <name>` / `mz info <name>` show the full record plus manifest and exports; `mz list` shows the local and global sections |
| Git installer | `github:<user>/<repo>`, `@vX.Y.Z` tags, `#branch`, `#<commit>`, `https://…git` URLs, `git+https://` prefix, local directories, local `.tar.gz` archives |
| Manifest | `mozhi.toml` `[package]` (name/version/description/main/type) + `[dependencies]`; legacy `package.toml` accepted; structural validation, PKG002 on malformed input |
| Imports | `import pkg`, `import pkg as alias`, `from pkg import fn1, fn2`; resolution priority: `./.pkg/<name>` first (also probed on every ancestor of the importing script's directory), then the legacy/nxc/spec roots, then the global `~/.mozhi/packages` — installed packages shadow the standard library (a package named `math` shadows the builtin `math` module; removing the package restores it) |
| Visibility | `pub fn` (and `public fn`) marks exports; package modules that use `pub` anywhere expose only their public functions — private access is PKG011; missing symbols are PKG010 |
| Dependencies | Recursive install (same scope as the parent), dependency chains capped at 16, cycle detection (PKG006), duplicate/identity dedup, conflict detection on normalized source identity (PKG015), `mozhi.lock` written inside projects |
| Uninstall/update | uninstall removes the package from whichever scope owns it (local `.pkg` first, then global) and protects packages that others still depend on (PKG015); update re-resolves from the recorded source and refreshes the owning scope |
| Safety | Git invoked through `execvp` with validated arguments (never a shell); https-only remote transports; symlink rejection during install; 8 MiB per-file cap; atomic installs (staging dir + rename, backup + rollback); no package-supplied script is ever executed; credentials never echoed |
| Errors | PKG001–PKG016 registered in the diagnostics registry (`mz explain PKG003`), docs URLs resolve on mozhi-doc |

## Honest boundaries (planned, not in this build)

- **Library MZX artifacts** (`mz pkg build <pkg> --format mzx`): the MZX
  library encoder with export symbol tables and integrity metadata ships in
  a later 3.14.x patch; today the command reports a structured BLD001 error
  and `--format source` validates the package and records its exports.
- **Portable MZX bundling** of package dependencies is planned work.
- **`mz list --available`** reads the official registry index (cached; needs
  one online fetch when the cache is empty).

## Reference package

`github:crossberry-in/mz-math` is the maintained example:

```bash
# project-local: packages land in <cwd>/.pkg/, project gets pkg.json
mz i github:crossberry-in/mz-math

# global: packages land in ~/.mozhi/packages, registry ~/.mozhi/pkg.json
mz i -g github:crossberry-in/mz-math
```

```text
import math
print(math.add(10, 20))     # 30
print(math.multiply(5, 6))  # 30
```

```bash
mz pkg info            # registry: NAME VERSION SCOPE SOURCE
mz pkg info math       # full record: version, source, commit, exports
```

Pinned: `mz i github:crossberry-in/mz-math@v1.0.0`.
