# Registry Manager — `mz i rg`

Status: shipped in **3.16.1** (npm launcher, `npm/lib/rg.js`) and
**3.16.4** (native interpreter CLI, `interpreter/src/mz_rg.cpp`). Both
implementations share the same config file, cache layout, command grammar
and RGxxxx codes, so `mz i rg add mozhi-cb/mzpkg` behaves identically for
install.sh users and npm launcher users.

The registry manager configures **additional package registries** next to the
default mozhi-doc registry. `mz install`, `mz search` and the registry
manager itself then resolve packages across all of them. It works in the
Node launcher (`npm/lib/rg.js`) and, since 3.16.4, in the interpreter binary
itself (curl over execvp — no shell, tokens passed through 0600 header
files), so it behaves identically on x86_64 Linux, ARM64 Linux,
Android/Termux, Alpine and macOS wherever the interpreter runs.

## Commands

| command | aliases | what it does |
| --- | --- | --- |
| `mz i rg` | `mz rg` | help **plus the configured registries** |
| `mz i rg add <spec>` | `mz add rg <spec>` | register a registry |
| `mz i rg list` | `mz rg list`, `mz i rg ls` | list configured registries + cache state |
| `mz i rg remove <name>` | `mz i rg rm` | safe removal (refuses while packages are installed) |
| `mz i rg update [name]` | — | refresh manifest caches (exit 1 if any registry fails) |
| `mz i rg search <pkg>` | — | search across default + all added registries |

`<spec>` is one of:

- **GitHub-hosted** — `mz i rg add mozhi-cb/mzpkg` fetches
  `mozhi-registry.json` from the repo root (`--branch` picks the branch,
  `--path sub/dir` picks a subdirectory, `--name` overrides the registry
  name, which defaults to the repo name).
- **Plain URL** — `mz i rg add https://example.com/registry/` serving
  `mozhi-registry.json` (or `registry.json`).
- **Local directory** — `mz i rg add ./demo-registry` (demos, tests,
  air-gapped use).

Adding a registry validates its manifest immediately: a registry that
cannot be loaded is not persisted.

## Demo registry

`mozhi-cb/mzpkg` is the official demo registry and the acceptance target:

```sh
mz i rg                        # help + registries
mz i rg add mozhi-cb/mzpkg     # → registry added: mzpkg (2 packages)
mz i rg list
mz i rg search Random          # → Random v1.0.0 (registry mzpkg)
mz install Random              # release tag v1.0.0 + checksum verification
mz install hello               # registry-relative package (pkgs/hello/mod.mz)
mz uninstall hello
mz i rg update
mz i rg remove mzpkg
```

The repo carries a GitHub Actions workflow (`.github/workflows/registry.yml`)
that validates the manifest on every push, self-tests `rg add` +
relative-package install/uninstall, and **auto-packages every `pkgs/<name>/`
directory into `<name>.mz.pkg.zip` release assets on `v*` tag push** —
relative packages become installable release assets without manual steps.

## Package distribution styles

Registry entries support the same shapes as registry v1/v2 manifests:

- **Release-tag package** — `"repo": "mozhi-cb/mzpkg", "tag": "v1.0.0"`:
  `mz install` fetches `<name>.mz.pkg.zip` from that GitHub release and
  verifies it against `checksums-sha256.txt` when present. MZX release tags
  are pinned exactly this way.
- **Registry-relative package** — `"source": "pkgs/hello/mod.mz"`: the file
  lives *inside the registry* and is fetched from the registry's own
  location (raw/API with token for private GitHub repos, direct read for
  local dirs, plain fetch for URL registries). Installed single-file
  packages land in `~/.mozhi/libs/` and are recorded in the libs ledger.
- **Native packages** install through the same release flow: a manifest with
  a `[package] binary = "dist/release/<tool>"` field ships the tool inside
  `<name>.mz.pkg.zip`; the launcher gives exactly that file execute
  permission and never runs build hooks during install.

## Configuration persistence

```
~/.mozhi/registries.json        registry list (mode 0600, never inside a repo)
~/.mozhi/cache/registries/      per-registry manifest cache + fetch metadata
~/.mozhi/auth.json              optional {"github": "<token>"} (chmod 600)
```

`registries.json` records, per registry: `name`, `kind`
(`github`/`url`/`local`), the source (`repo`+`branch`, `url` or `dir`),
an optional `subpath`, and the `added` timestamp. Installs and searches read
fresh manifests first and fall back to the cached copy offline (output is
annotated `(cache)`); `mz i rg update` refreshes all caches.

## Private registry authentication

The GitHub token is resolved in this order:

1. `$GITHUB_TOKEN`
2. `$MOZHI_GH_TOKEN`
3. `$GH_TOKEN`
4. `~/.mozhi/auth.json` → `{"github": "…"}` (a warning is printed if the
   file mode is group/other-readable)

Tokens are attached **only** to GitHub endpoints (raw/api) — never to
user-configured URL registries — and are never written to source files,
config files or commits, and never printed. If a registry is private or the
token is rejected, `rg add`/`rg update` fail with `RG3001` and the
remediation hint above.

## Error codes

All failures print `mz: error <CODE>: <message>` plus a `hint:` line.

| code | meaning |
| --- | --- |
| `RG1001` | usage error / invalid spec / unknown subcommand |
| `RG1002` | registry name or source already configured |
| `RG1003` | unknown registry name (for remove/update) |
| `RG2001` | network error / registry unreachable |
| `RG2002` | manifest is not valid JSON |
| `RG2003` | manifest schema invalid (shape, names, duplicates, …) |
| `RG2004` | no manifest found at the configured location |
| `RG3001` | registry is private or the token was rejected |
| `RG4001` | unsafe removal — packages still installed from it (`--force` overrides) |

## Running remote files — `mz run <url>`

```sh
mz run "https://raw.githubusercontent.com/mozhi-cb/mzpkg/main/demo/hello.mz"
mz run "https://example.com/test.mzx" --script-arg value
```

The launcher streams the file to a private temp copy in chunked writes —
memory stays constant **whatever the file size** and there is no download
size cap — then runs it with the interpreter and removes the copy. Every run
prints what it fetched before executing; remote code execution stays an
explicit user action. The MZX format's own bounded-format checks (CRC32,
header/section budgets — file budget 1 GiB since 3.16.1, all length fields
u32) still apply to what the interpreter loads. Error codes: `RUN1001`
usage, `RUN1002` interpreter missing, `RUN2001` network, `RUN2002` HTTP
status, `RUN2003` empty body.

## Tests

| suite | scope |
| --- | --- |
| `tests/rg_test.sh` (36 checks) | npm launcher — success / failure / corrupted metadata / network errors / private repositories — offline, against `tests/rg_mock_server.py` |
| `tests/rg_native_test.sh` (56 checks) | native interpreter CLI — the same five categories plus release-tag installs (deflate + stored zips, checksum verification, asset-less releases, traversal-zip rejection, local `.zip` archives) |
| `tests/runurl_test.sh` (9 checks) | 24 MiB byte-exact streaming, arg passthrough, temp cleanup, error codes, local passthrough |
| `tests/rg_acceptance.sh` (10 checks) | npm launcher — the six acceptance commands live against `mozhi-cb/mzpkg` |
| `tests/rg_acceptance_native.sh` (11 checks) | native CLI — the same live acceptance flow, including import + run of the installed package |

## Non-claims

- Registry manifests are fetched over TLS from the sources you configure;
  `checksums-sha256.txt` verification applies to release-tag packages only —
  registry-relative single files have no published checksum.
- The registry manager does not sign or authenticate manifests; a
  compromised registry source can serve malicious package metadata. Pin
  registries you trust, or use local registries for air-gapped review.
- `mz run <url>` is remote code execution by design; the notice it prints is
  informational, not a sandbox.
