# Package Manager — 3.14.0-alpha.1 Implementation Status

Status: **implemented subset (M1 + M2), honestly scoped**. Everything
described here as implemented is covered by `tests/pkg_manager_test.py`
(26 checks, temporary local Git repositories, no network required) and
`tests/pkg_resolve_test.py` (23 checks). Everything described as planned
is **not implemented** and must not be presented as working.

## Implemented in 3.14.0-alpha.1

| Area | Detail |
| --- | --- |
| CLI surface | `mz install/uninstall/update/list [--available]/search/info`, `mz pkg create/build/verify/inspect/list/clean`, `mz cache info/clean` |
| Git installer | `github:<user>/<repo>`, `@vX.Y.Z` tags, `#branch`, `#<commit>`, `https://…git` URLs, `git+https://` prefix, local directories, local `.tar.gz` archives |
| Manifest | `mozhi.toml` `[package]` (name/version/description/main/type) + `[dependencies]`; legacy `package.toml` accepted; structural validation, PKG002 on malformed input |
| Package root | `$MOZHI_PACKAGES` or `~/.mozhi/packages/<name>/` (legacy `~/.mozhi/pkg/` still resolves); `~/.mozhi/cache/git/`, `~/.mozhi/installed.toml` |
| Imports | `import pkg`, `import pkg as alias`, `from pkg import fn1, fn2`; resolution priority: installed packages over the standard library (a package named `math` shadows the builtin `math` module; removing the package restores it) |
| Visibility | `pub fn` (and `public fn`) marks exports; package modules that use `pub` anywhere expose only their public functions — private access is PKG011; missing symbols are PKG010 |
| Dependencies | Recursive install, dependency chains capped at 16, cycle detection (PKG006), duplicate/identity dedup, conflict detection on normalized source identity (PKG015), `mozhi.lock` written inside projects |
| Safety | Git invoked through `execvp` with validated arguments (never a shell); https-only remote transports; symlink rejection during install; 8 MiB per-file cap; atomic installs (staging dir + rename, backup + rollback); no package-supplied script is ever executed; credentials never echoed |
| Errors | PKG001–PKG016 registered in the diagnostics registry (`mz explain PKG003`), docs URLs resolve on mozhi-doc |

## Honest boundaries (planned, not in this build)

- **Library MZX artifacts** (`mz pkg build <pkg> --format mzx`): the MZX
  library encoder with export symbol tables and integrity metadata ships in
  a later 3.14.0 alpha; today the command reports a structured BLD001 error
  and `--format source` validates the package and records its exports.
- **Portable MZX bundling** of package dependencies is planned work.
- **`mz list --available`** reads the official registry index (cached; needs
  one online fetch when the cache is empty).

## Reference package

`github:crossberry-in/mz-math` is the maintained example:

```bash
mz install github:crossberry-in/mz-math
```

```text
import math
print(math.add(10, 20))     # 30
print(math.multiply(5, 6))  # 30
```

Pinned: `mz install github:crossberry-in/mz-math@v1.0.0`.
