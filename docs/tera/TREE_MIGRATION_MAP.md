# Source Tree Migration Map — current layout → tera target architecture

Status: **mapping only (no files moved in 3.20.0-tera)**. Master prompt §10
defines a target organization but explicitly states it is "not permission
to delete or blindly reorganize existing files". This document maps every
current top-level directory to its target location, marks what is safe to
move now, and what must wait for the .mz driver/runtime milestones. Each
later migration step executes one row at a time with `make test` green
before and after.

## 1. Mapping

| Current | Target (§10) | Move now? | Rationale / blockers |
|---|---|---|---|
| `selfhost/frontend/*.mz` | `src/frontend/` + `selfhost/compiler/` | later | The .mz frontend is executed by the C++ substrate from these paths (tests, parity corpus, dispatcher). Moving it breaks the stage-3/4 harnesses; move together with the .mz driver work. |
| `native/*.mz` | `src/backend/` | later | Same coupling: `mz build`/selfhost dispatcher resolve these paths; the differential suites pin them. |
| `native/work/` (generated corpus) | out of source tree (test fixtures / generated, git-ignored) | **yes (safe)** | 267 .mz + 193 .c + 117 .py generated evolution artifacts inside the source tree. |
| `std/*.mz` | `src/runtime/stdlib` or stays `std/` | later | Consumers resolve stdlib by name; a move needs the loader updated in the same commit. |
| `libs/` vs `public/libs/` | single canonical `libs/` | **yes (safe)** | Exact duplication; keep `libs/`, regenerate or drop `public/libs/` after checking site references. |
| `pkgs/` | `packages/` | later | Works today; rename is cosmetic and touches npm/installer test paths. |
| `interpreter/` (C++ substrate) | `src/interpreter/` + `src/cli/` | later | Load-bearing bootstrap: Makefile, 60+ test scripts, npm packaging, installer payloads all reference `interpreter/build/mozhi`. Move only with a build-system migration in one atomic, tested commit. |
| `mozhi-fast/` + `compiler/` (Rust substrate/oracle) | `selfhost/bootstrap/` | later | Embedded via `MZ_EMBEDDED_NATIVE`; retired once the .mz compiler self-hosts (policy §26). |
| `runtime/` (Rust crates) | fold into substrate block or delete unused crates | audit per crate | Several crates are scaffolded but unused by the release binary; each gets keep/fold/delete decision in the audit follow-up. |
| `tests/`, `bench/`, `benchmarks/` | `tests/`, `tools/` | partially safe | Harness dirs are stable; only scripts move. |
| `docs/` | `docs/` | already target | — |
| `installer/`, `npm/`, `site/`, `wasm/`, `cmd/` | distribution tooling (not in §10 tree) | keep | Out of the language-core target layout by design. |

## 2. Executed in 3.20.0-tera (code-level structure, zero path moves)

- Manifest schema extension + migration: `mzpkg.toml` (canonical tera
  form) > `mozhi.toml` > `mz.toml` > `package.toml`, implemented in both
  the import-time resolver (`mz_pkg.cpp`) and the package manager
  (`mz_pkgman.cpp`), tested in `tests/pkg_publish_test.py`.
- `mz pkg create --layout external` scaffolds the §5 external-package
  repository shape (`mzpkg.toml`, `src/`, `tests/`, `examples/`, `build/`,
  `.github/workflows/verify.yml`; `native/` + `adapters/abi/` are created
  only when a package actually has native code — no empty directories).
- Dead file `interpreter/src/interpreter.c.orig` flagged for deletion with
  the first safe restructure commit.

## 3. Migration procedure (per row)

1. Branch `tera/tree-<name>`.
2. `git mv` + reference sweep (`rg` over Makefile, tests, scripts, docs).
3. Full `make test` + package suites + `tests/pkg_publish_test.py`.
4. Benchmarks vs the pinned 3.20.0 baseline (no regression tolerance).
5. Verification report appended to `docs/tera/PHASE_STATUS.md`.
