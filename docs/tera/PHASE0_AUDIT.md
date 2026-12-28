# Phase 0 — Full Source Repository Audit (v3.20.0-tera)

Status: **complete** (this document). Base audited: `main` at `bb65aed`
plus the tera feature branch. The audit precedes any structural change, as
required by master prompt §10 ("audit the actual repository before
changing its structure").

## 1. Method

File-extension inventory over the whole tree (generated artifact dirs
excluded: `.git`, `node_modules`, `build`, `target`, `dist`, `__pycache__`),
component-by-component reading of the build graph (`interpreter/Makefile`),
and the governing policy already on record (`docs/SELFHOST_POLICY.md`).

## 2. Language inventory (top-level → counts)

| Directory | .mz | C++ | C | Rust | Go | Python | JS/TS | Role |
|---|---|---|---|---|---|---|---|---|
| `interpreter/` | — | 38+34 hdr | 6 | 1 | — | — | — | **Bootstrap substrate**: the production CLI/interpreter (C++17) that executes .mz; embeds the Rust bytecode compiler |
| `native/` | 34 | — | — | — | — | — | — | **Pure .mz backend**: self-hosted native code generator (targets x86_64/aarch64/riscv64, optimizer passes, peephole, MIR verify) |
| `native/work/` | 267 | — | 193 | — | — | 117 | — | Generated evolution corpus + differential harnesses (artifacts, not source) |
| `selfhost/` | 49 | 1 | — | 1 | — | 2 | — | **Pure .mz frontend**: lexer, parser, semantic, MIR gen/verify, borrow checker track, parity corpus (the C++/Rust files are dev tools) |
| `std/` | 13 | — | — | — | — | — | — | Pure .mz standard library (core, string, math, json, http, crypto, collections, os, path, regex, random, datetime, testing) |
| `libs/`, `public/libs/` | 8+8 | — | — | — | — | — | — | Pure .mz example libraries (duplicated pair — see §5) |
| `compiler/` | — | — | — | 27 | — | — | — | **Legacy Rust frontend** (bootstrap oracle, classified "temporary" by policy §6; slated for replacement, not extension) |
| `mozhi-fast/` | — | — | — | 18 | — | — | — | Rust bytecode VM; embedded into the C++ binary via `MZ_EMBEDDED_NATIVE` (bootstrap substrate) |
| `runtime/` | — | — | 1 | 16 | — | — | — | Rust support crates (engine harness, net/io/time/fs/gc/memory/process/async crates — partly scaffolded) |
| `pkgs/` | 12 | — | — | 9 | — | — | — | In-repo packages (text, math, fs, lexer; lexer has a Rust `native/` accelerator built through the MZX single-command build) |
| `interpreter/vendor/` | — | — | 207 vendored | — | — | — | — | RFC 6234 SHA family (vendored C, build-time only) |
| `installer/`, `cmd/` | — | — | — | — | 20 | — | — | Go installer + TUI (distribution tooling, not language core) |
| `npm/`, `bindings/` | 10 | 2 | 1 | 4 | — | 2 | ~19 | Distribution + FFI examples |
| `site/` | — | — | — | — | — | — | ~60 | Next.js website + mzpm registry UI (separate product surface) |
| `wasm/` | 1 | — | — | 1 | — | — | ~16 | mozhi-wasm build glue |
| `tests/`, `bench/`, `benchmarks/`, `scripts/` | 25 | — | 2 | 5 | — | ~58 | ~37 | Harnesses |

Totals: **443 .mz files**, 90 Rust, ~250 C/C++ (incl. vendored SHA), 20 Go,
~190 Python harnesses, ~95 JS/TS.

## 3. Component map (master prompt §2 → current implementation)

| Component (target = pure .mz) | Today | Self-host status |
|---|---|---|
| Lexer | C++ `interpreter/lexer.cpp` (bootstrap executor) + **`.mz` `selfhost/frontend/lexer.mz`** | .mz complete (stage 3, differential-tested) |
| Parser + AST | C++ + **`.mz` `selfhost/frontend/parser.mz`** | .mz complete (stage 3/4) |
| Semantic / type checker | C++ + **`.mz` `selfhost/frontend/semantic.mz`** | .mz complete (stage 4) |
| IR (MIR) | C++ export + **`.mz` `selfhost/frontend/mir.mz`** | .mz gen+verify complete (stage 4) |
| Optimizer | **`.mz` `native/opt_*.mz`** (O1/O2/O3 chains, LICM, unroll, GCP, DSE, CSE) | .mz complete backend-side |
| Code generator / backend | **`.mz` `native/target_{x86_64,arm64,riscv64}.mz`**, regalloc, peephole | .mz complete, differential-tested |
| Compiler driver | C++ `main.cpp` dispatch | .mz driver **planned (stage 5)** |
| Runtime / interpreter | C++ interpreter + Rust VM (bootstrap) | .mz runtime **planned** (largest remaining block) |
| Linker | ELF writer in `native/object_writer.mz` + object model `.mz` | .mz (backend-side) |
| Package manager | C++ `mz_pkgman.cpp` (this tera branch extends it) | .mz package manager **planned**; CLI stays bootstrap until parity |
| MZX builder + verifier | C++ `mzx_module.cpp` + `mz pkg build --format mzx` | working; .mz port planned |
| Dependency resolver | C++ install/update | working (git sources, locking) |
| Testing framework | C++ `cmd_test` + `std/testing/testing.mz` | hybrid; .mz-side present |
| CLI | C++ `main.cpp` | bootstrap (replaced last, per policy) |
| Registry client | C++ `mz_mzlib.cpp` (NEW in tera) + `mz_rg.cpp` | bootstrap until pkg manager migrates |

## 4. Honest classification

- **Pure .mz today**: `native/` backend, `selfhost/` frontend, `std/`, `libs/`,
  `pkgs/*/src` — the language implementation core is substantially
  self-hosted at the source level and runs on the C++ bootstrap substrate.
- **Bootstrap substrate (temporary by policy §26/107)**: `interpreter/`
  (C++ host that executes .mz) and `mozhi-fast/` + `compiler/` (Rust VM /
  legacy frontend, embedded or oracle). These are *load-bearing*: the .mz
  core cannot compile without them until the .mz driver + runtime land.
- **Distribution tooling (not language core)**: Go installer/TUI, npm
  launcher, site, wasm glue — out of scope for the pure-.mz rule.

## 5. Structural findings for the tree migration (§10)

1. `libs/` and `public/libs/` duplicate the same .mz libraries — one must
   become the canonical source, the other a build output or removed.
2. `interpreter/src/interpreter.c.orig` — dead backup file, delete.
3. `native/work/` mixes a generated evolution corpus into the source tree —
   should move to a `work/` or test-fixture location outside `native/`.
4. `interpreter/native/` (Rust `mozhi_runtime.rs` + `fast_ops.S`) lives
   inside the C++ directory but is Rust/asm — belongs to the substrate
   block, fine in place (it is built by `interpreter/Makefile`).
5. Manifest formats: three accepted names (`mozhi.toml`, `package.toml`,
   now `mzpkg.toml`/`mz.toml` on the tera branch) — precedence implemented
   and tested in `tests/pkg_publish_test.py`.
6. No master-prompt-§10 `src/{frontend,compiler,...}` layout exists yet;
   the target layout requires moving the C++ bootstrap substrate too, which
   is only safe together with the .mz driver/runtime milestones (the
   mapping is documented in `TREE_MIGRATION_MAP.md`).

## 6. Registry / packaging findings (§3–§9)

- Install machinery already supports multi-repo packages
  (`mz i github:<user>/<repo>[@tag|#ref]`, https-only, atomic installs).
- MZLib (`https://mzlib.vercel.app`) is live with 43 packages; its API is
  read-only — the publish endpoint is a documented missing API (see
  `MZLIB_API_NOTES.md`).
- The 16-check verification pipeline + publish flow are implemented on
  this branch (`mz pkg verify --full`, `mz pkg publish`), with reports.

## 7. Risk register (abridged)

- Biggest self-hosting gap: the .mz compiler driver + runtime (stages 5+).
  Until then, "pure .mz" means *the compiler's source is .mz*, executed by
  the bootstrap substrate — not yet a self-compiling binary.
- The Rust `compiler/` frontend is a differential oracle; removing it
  before .mz parity would weaken the verification story.
- `make test` is the compatibility gate for every restructure step.
