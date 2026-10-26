# Mozhi Packages

The Mozhi package manager ships with the npm distribution (`@crossberryweb/mozhi`,
commands `mozhi` / `mz`). The launcher implements it natively in Node.js — the
interpreter only needs to resolve installed packages at `import`.

## For users

```bash
mz install <name>                # from the registry (mozhi-registry.json)
mz install <name>@<tag>          # pin a release tag
mz install @user/repo[@tag]      # from any Git repo's tagged releases
mz install ./pkg.mz.pkg.zip      # manual / offline install from a zip
mz install ./pkgdir              # from a local package directory
mz list / mz search / mz uninstall
```

Install destinations: `~/.mozhi/pkg/<name>/` (global, default) or
`./.mozhi/pkg/<name>/` (`--local`). Legacy single-file registry libs go to
`~/.mozhi/libs/`.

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

## Interpreter resolution (v3.3.0)

`import x` / `import a from "x"` resolve in order:

1. Native modules (`math`, `json`, `web`, `http`, `fs`, `db`, `template`)
2. Installed packages: `./.mozhi/pkg/<x>/`, `$MZ_LIB/pkg/<x>/`, `~/.mozhi/pkg/<x>/`
   — each a dir with `package.toml` (manifest parsed leniently; entry defaults to
   `src/mod.mz` then `<x>.mz`, `mod.mz`, `main.mz`, `index.mz`). Loaded in a child
   environment and bound as a module object, so `x.fn()` works for bare imports.
3. Flat libs: `./.mozhi/libs/`, `$MZ_LIB`, `~/.mozhi/libs/`, `./`, `./mozhi_modules/`, `./src/`
4. Registry cache + GitHub auto-download of single-file libs (legacy behavior)
5. IMPORT001: `package 'x' is not installed` with `mz install` help

File-path imports (`import m from "../src/mod.mz"`) resolve against the running
script's directory first, so packages and tests work from any CWD.

## Tests

`tests/pkg_test.sh` (wired into `make test`) runs the full package lifecycle
offline against a mock registry + GitHub API (`tests/pkg_mock_server.py`) in a
sandboxed HOME: 40 checks covering scaffold → verify → zip → install → import →
uninstall, registry/repo/tag/legacy install paths, and rejection of malformed
packages (missing manifest, missing name, name mismatch, zip-slip).
