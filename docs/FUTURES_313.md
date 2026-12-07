# Mozhi 3.13 Futures

Status: documentation and release engineering only. Nothing in this file adds
language features. This document is the repository-side mirror of the futures
plan for the 3.13.0 release cycle and its successor work.

---

## 1. What the 3.13.0 cycle is

3.13.0 is the **public distribution release**: it makes the language installable
by anyone without repository access, unifies the version users see, and adopts
the graphics engine specification as the plan of record for the next cycle.

What 3.13.0 ships (all verified in-repo before the release tag):

| Item | Where | Status |
| --- | --- | --- |
| Interpreter version unified at 3.13.0 (`MOZHI_VERSION`, single source of truth) | `interpreter/include/mz_version.h` | PLANNED → merged with release |
| Public binary release on `crossberry-in/mozhi-doc` (interpreter 7 targets + TUI 5 targets + SHA-256 sums) | `.github/workflows/release.yml` | PLANNED → merged with release |
| Cross-repo publish credential: PAT stored as environment secret `MOZHI_DOCS_TOKEN` (environment `release`) | repo settings, private repo | PLANNED → set with release |
| Auto-detect installer: OS + libc + CPU detection, redirect-based latest-release download, SHA-256 verify, `~/.local/bin` install, smoke test | `crossberry-in/mozhi-doc` root `install.sh` | PLANNED → merged with release |
| Graphics engine specification adopted | `docs/GRAPHICS_SPEC.md` | PLANNED → merged with release |
| npm package version aligned to 3.13.0 | `npm/package.json` | PLANNED → merged with release |

Measured behavior of the 3.13.0 baseline (unchanged from 3.12.0/3.11.0 toolchains):

```text
$ mozhi --version                 # distributed interpreter, after 3.13.0
Mozhi 3.13.0

$ mz --version                    # experimental native compiler, unchanged on purpose
Mozhi 3.12.0 (experimental native)
```

The `mz` native compiler banner stays `3.12.0 (experimental native)`: the
conformance workflow pins it (`universal-312.yml:30`), the website binary gates pin
it (`website-binaries.yml`), and the Go `mz-installer` registry pins the 3.12.0
website tarballs (`installer/website_registry.go:20`). Renaming that line is its own
release decision, not a side effect of the distribution release.

## 2. Graphics Engine (PLANNED)

The complete capability audit, syntax compatibility report, runtime architecture,
crate plan, phase roadmap and test strategy live in [`docs/GRAPHICS_SPEC.md`](GRAPHICS_SPEC.md).
Nothing below is implemented; every item follows the spec's phases and validation
gates.

| Future | Status | Spec part | First release (target) |
| --- | --- | --- | --- |
| Terminal canvas + ASCII/Unicode block rendering + basic colors | PLANNED | C, E Phase 1 | 3.14.0-alpha.2 |
| Truecolor/HEX, gradients, primitives, math helpers | PLANNED | C, E Phase 2 | 3.14.0-beta.1 |
| Pixel Art Engine, Icon Creator, MZPIX/MZART/MZICON, PNG/BMP export | PLANNED | C, E Phase 3 | 3.14.0 |
| Sprite Engine + Animation Engine, GIF export | PLANNED | C, E Phase 4 | 3.15.0-alpha.1 |
| CLI animation components, interactive editor, SVG | PLANNED | C, E Phase 5 | 3.15.0 |
| Conversion pipelines + remaining exports | PLANNED | C, E Phase 6 | 3.16.0-alpha.1 |
| Performance, ARM64, security hardening, docs completion | PLANNED | C, E Phase 7 | 3.16.0 |
| Frame-sink host interface + scaffolding (no behavior change) | PLANNED | C, E Phase 0 | 3.14.0-alpha.1 |

Explicit non-claims carried over from the spec: no JPEG support claim, no
Windows/macOS graphics support claim (out of scope today), no interactive editor
before Phase 5, and no graphics builtin advertised before it runs in a published CLI.

## 3. Distribution model from 3.13.0 on

- The private repository never hosts releases. Everything installable is published
  to the public `crossberry-in/mozhi-doc` releases by CI.
- One install command, auto-detecting platform:

```bash
curl -fsSL https://github.com/crossberry-in/mozhi-doc/raw/main/install.sh | bash
```

- The installer downloads from `releases/latest/download/` (redirect-resolved, no
  API quota), verifies SHA-256, installs the interpreter as `mozhi` into
  `~/.local/bin`, and refuses mismatched checksums or unsupported platforms
  with explicit diagnostics.
- `MOZHI_VERSION=…` / `--version vX.Y.Z` pin a specific release; `latest` is the
  default. `--system` installs to `/usr/local/bin` when the user has rights.
- The npm line (`@crossberryweb/mozhi`) stays the full-language CLI for Node users
  and is version-aligned (3.13.0) for this cycle.

## 4. Honesty rules for this cycle

The rules from `docs/FUTURES_312.md` §1 carry over unchanged: a future enters user
documentation only when a published CLI runs its syntax. 3.13.0 advertises **no new
language constructs** — its user-visible change is *who can install Mozhi and how*.

## 5. Universal Error Intelligence Engine (3.14.0 cycle)

Shipped in-tree during this cycle (see `docs/ERROR_ENGINE.md`): one
central diagnostics engine now carries the unified code registry
(`SRC001`/`SRC002`/`TYP001`/`IMP001`/`BLD001`/`RT001`/`RT002`/
`MEM001`/`ABI001`/`IO001`/`USG001`), per-code knowledge base, Error
IDs, the smart formatter, the JSONL error history, the local analyzer
and the safe auto-fix framework (`mz fix` previews only; `--apply`
required to write). New CLI commands: `errors`, `explain`, `check`,
`doctor`, `fix`. Execution fuel (`RT002`) is off by default
(`--fuel N` / `MOZHI_FUEL`). Registry docs pages are mirrored on
mozhi-doc (`/errors/<CODE>`). Status:

| Future | Status | First release (target) |
| --- | --- | --- |
| Unified registry + knowledge base + Error IDs | DONE (in-tree) | 3.14.0 |
| Smart formatter + JSON `errorId`/`unifiedCode` | DONE (in-tree) | 3.14.0 |
| Error history (`mz errors …`) | DONE (in-tree) | 3.14.0 |
| `mz explain` / `mz check` / `mz doctor` | DONE (in-tree) | 3.14.0 |
| Safe auto-fix framework (`mz fix`) | DONE (in-tree) | 3.14.0 |
| Fuel limits (RT002) | DONE (in-tree) | 3.14.0 |
| Pixel-art error UI artwork | DONE (docs/assets/error-ui) | 3.14.0 |
| mozhi-doc per-code pages | DONE (site routes) | next site build |
| LSP surfacing of unified codes | PLANNED | 3.15.0 |
