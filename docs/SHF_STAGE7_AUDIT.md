# SHF Stage 7 Audit — Full Self-Hosting Implementation

Status: **audited on the tree**, branch `feat/selfhost-mz-stage7`, base
`129d0b8` (stage 6 tip). Every claim below was verified on this machine
during the Stage 7 git audit; nothing is taken from prior reports on trust.

## 0. Git audit results (mandatory first action, executed)

| Check | Result |
|---|---|
| remote `main` HEAD | `f1674e6` ("repoint doc-repo publishes to crossberry-in/mz-docs") — confirmed twice via `git ls-remote origin`; untouched |
| stage 6 baseline | `origin/feat/selfhost-mz-stage6` = `129d0b8` ("docs(selfhost): SHF stage 6 report - evidence, measurements, bootstrap matrix"); commits `55a9782..129d0b8` all present, including the Stage 6 report/audit documents |
| local clone state | was shallow (`grafted` history) and stale: local `main` at the superseded `10ce3ef` (ahead 1, behind 95). `git fetch --unshallow` + full ref fetch restored all branches/tags; `git ls-remote` then matched local `origin/*` refs exactly |
| uncommitted changes | 480 files, **all file-mode noise** (sandbox umask, `100644→100755`; zero content deltas via `--numstat`); `core.filemode=false` applied in both the main checkout and the Stage 7 worktree; nothing committed |
| staged / stash / untracked | empty (`git diff --cached --stat`, `git stash list`, `git status --porcelain` minus mode noise) |
| stale commit `10ce3ef` | contents verified superseded (merge-base `cef00c8`; `docs/FUTURES_313.md`, `docs/GRAPHICS_SPEC.md`, `CHANGELOG.md`, `interpreter/include/mz_version.h` all exist on `origin/main`); preserved on `backup/stale-3.13.0-release`, then local `main` fast-forwarded to `origin/main` (`f1674e6`) |
| parallel-agent branches | `feat/mz-safe-hybrid-roadmap` (merged PR #17), `feat/selfhost-mz-frontend` (stage 5 tip), `feat/selfhost-phase1-audit`, `feature/mz-fli-runtime`, `perf/indexed-c-env-frames`, `security/v3.1-fs-hardening`, `agent/*`, `arena/*` — none contain Stage 7 work |
| `feat/selfhost-mz-stage7` | did not exist; created fresh from `129d0b8` in the isolated worktree `/home/z/my-project/mozhi-stage7` |
| environment repair | sandbox recycle had destroyed the interpreter build and the `rustc` binary (the standalone toolchain at `/home/z/my-project/rust` kept cargo 1.85.0 but lost `rustc` + `rust-std`); restored `rustc` 1.85.0 and the matching `rust-std` component from `static.rust-lang.org/dist` into the same prefix, then rebuilt the bootstrap interpreter from this tree (Mozhi 3.18.0 + embedded staticlib) |

### Baseline re-established on this machine before any change

- **16/16 stage 1–6 suites pass** (lexer, parser, semantic, mir, parity,
  corpus_semantic, corpus_lower, native_parse, selfhost_parse,
  opt_adapters, opt, opt_equiv, driver, safe, selfhost_pipeline, borrow),
  exit 0.
- **5/5 dogfood parts pass** (lexparse / semir / t1 / t2 / s5).
- **Live differential executed**: `python3 tools/run_safety_differential.py`
  → `DIFFERENTIAL PASSED: Rust and Mozhi verifiers agree on every
  document` — 34/34 byte-identical verdicts (11 accepts, 23 rejections).
- **`cargo test --workspace --offline`**: 66 suites, 115 tests, 0 failures
  (`mozhi-mir`: 65 tests, matching the stage 6 report).

## 1. Existing functionality (verified, not duplicated)

### 1.1 MZ-Safe Phases 1–2 (normative Rust + Mozhi port)

- Rust: `compiler/mir/src/lib.rs` (`Type::{Number,Bool,String,Owned,Ref}`,
  `Inst` incl. `Move/Drop/AllocOwned/BorrowShared/BorrowMut/ReadRef/
  EndBorrow`, budgets, typing table, `MAX_REGIONS=1024`),
  `interchange.rs` (v1 frozen + v2 memory-bearing, strict field order,
  re-verify on decode), `safety/{ownership,loans}.rs` (Phase 1 GFP +
  Phase 2 loan validity must-analysis and relevance may-liveness).
- Gates: engine, MZX and `compiler/backend/native` reject memory-bearing
  modules (`MZS010` / unknown-opcode gates).
- Mozhi port: `selfhost/frontend/mir_safety.mz` (1046 lines; typing,
  ownership, orchestration) + `region.mz` (`rg_`), `loan.mz` (`ln_`:
  validity + relevance dataflows), `borrow_check.mz` (`bc_`: the walk
  with checks). Byte-identical diagnostics on the frozen 34-document
  corpus (`parity/safety/`, s01–s34 + `expected.txt`).

### 1.2 Self-hosted frontend (Stages 1–5)

`lexer.mz` → `parser.mz` → `semantic.mz` → `mir.mz` (lowering +
interchange **v1 writer** only) → `mir_check.mz` (structural, v1
profile) → `opt.mz` (O0–O3, verify-after-every-pass with rollback) →
`mir_interp.mz` (reference evaluator, v1 scalar profile only) →
`driver.mz` + `mzc.mz` (CLI). The driver's `drv_verify_text` **rejects
version 2** (`DRV002 unsupported interchange version … for scalar
verification`) and `mir_check.mc_module` rejects memory opcodes as
`unknown instruction op`.

### 1.3 The frozen contract that Stage 7 must preserve

- Phase 1 corpus s01–s15 and Phase 2 corpus s16–s34 verdicts are frozen
  and must remain byte-identical; `expected.txt` is captured from the
  Rust oracle and re-checked live by `tools/run_safety_differential.py`.
- Interchange v1 documents stay byte-identical (scalar modules write
  version 1; `parity_test.mz` compares against frozen production
  documents).
- The engine/MZX/native-backend gates keep rejecting what they cannot
  execute; nothing may bypass a verifier to make a test pass.

## 2. Missing functionality — the exact Stage 7 gap

Reproduced on this machine (not taken from the stage 6 report):

1. **No source syntax for borrows.** `borrow_shared`, `borrow_mut`,
   `read_ref`, `end_borrow` (and the Phase 1 `alloc_owned`/`move`/`drop`)
   exist in both verifiers but cannot be expressed by `.mz` source: the
   lowering has no constructs for them. `mzc build` of a program using
   owned/borrow operations is impossible today; the only route into the
   safety verifiers is hand-written interchange JSON.
2. **The Mozhi interchange writer emits v1 only** (`ml_to_interchange`,
   hardcoded `"version":1`). The contract in `docs/MZ_SAFE.md` §8 says a
   memory-bearing module must write version 2; the Mozhi side cannot.
   There is no Mozhi v2 reader, so no Mozhi-side round trip exists.
3. **Driver/structural verification stops at v1.** `drv_verify_text`
   rejects version 2 (`DRV002`); `mc_module` has no `Owned:`/`Ref:` slot
   tags and rejects all seven memory opcodes. Only the `msf_verify`
   safety layer accepts v2 (driven by the corpus runner, not by the
   driver).
4. **`mzc check` fails on imported modules** (reproduced): `util.mz`,
   `mir_model.mz` stop at `SHM001 'import'` (lowering has no import
   construct); `opt.mz`, `driver.mz` stop at semantic `SHS004 unknown
   function` — plain imports (`import mir_check` + unqualified
   `mc_module(...)`) are not resolved because the semantic layer never
   loads the imported modules' function lists (`se_check_with(prog,
   extern)` exists but nothing populates it from `import` statements).
5. **No aggregates in the self-hosted lowering.** Method calls
   (`.len()/.has()/.push()/.pop()/.split()`), array/map literals,
   indexing (`a[i]`, `m[k]`, and index assignment) are all `SHM001`. A
   survey of the 16 core frontend modules counts 147 index sites in
   `parser.mz`, 69 in `mir.mz`, 52 in `mir_safety.mz`, 73 in
   `semantic.mz` and a bounded method set (`len`, `has`, `push`, `pop`,
   `split` + two native adapter calls). This is exactly why
   `mzc build -O0` lowers 0 of 16 modules.
6. **`mir_interp.mz` executes the v1 scalar profile only** — it rejects
   `move`/`drop`/`alloc_owned` and the four loan opcodes, so no lowered
   program using ownership can be executed by the reference evaluator.
7. **Path-insensitive loan handling at loops** (documented Stage 6
   limitation #1): validity uses a must-analysis with intersecting joins;
   a loan ended inside a loop body and used after the back-edge is
   rejected even for a provably-safe single-iteration shape.
8. **Bootstrap substrate**: `interpreter/Makefile` compiles
   `../mozhi-fast/src/embedded.rs` into a staticlib linked into the
   bootstrap interpreter itself (`-DMZ_EMBEDDED_NATIVE …
   build/libmozhi_compiler.a`, 20.6 MB on this machine). The `.mz`
   frontend runs on a binary that embeds a Rust library — the hard
   bootstrap fact from the stage 6 audit, still true.

## 3. Architecture decisions for Stage 7

1. **The Rust verifier stays normative; the Mozhi port must mirror it.**
   Every semantics-bearing extension (loop-precision loan rules, any new
   opcode typing) is defined in `compiler/mir` first and ported to `.mz`
   with byte-identical error strings, then frozen into the differential
   corpus as new documents (s35+) alongside the untouched s01–s34.
2. **The v2 writer is a Mozhi-side completion, not a format change.**
   `ml_to_interchange` keeps v1 byte-identical for scalar modules and
   writes `"version":2` with the exact Rust field order for
   memory-bearing modules (`Owned:<scalar>`, `Ref:Shared|Mut:<scalar>`
   tags; `alloc_owned {dst,type}`, `move {dst,src}`, `drop {slot}`,
   `borrow_shared|borrow_mut {dst,src,region}`, `read_ref {dst,ref}`,
   `end_borrow {ref}`). A deterministic Mozhi v2 reader is added for
   round-trip tests; unsupported constructs in the reader are rejected
   explicitly (no silent opcode omission).
3. **Borrow source syntax uses MZ-Safe intrinsic calls, not new
   operators.** `borrow_shared(x)`, `borrow_mut(x)`, `read_ref(r)`,
   `end_borrow(r)` plus the Phase 1 owned forms `alloc_owned(t)`,
   `move_from(x)`, `drop_owned(x)` parse as ordinary calls; semantic and
   lowering recognize them as MZ-Safe intrinsics and emit the four/seven
   memory opcodes with typed slots. This keeps the lexer, precedence
   ladder and every existing AST shape untouched — zero risk to the
   frozen parse differentials — and makes the intrinsics verifiable at
   the semantic layer (arity, re-borrow, non-owned receivers) before
   lowering. Rust-style `&x`/`&mut x` operators would require lexer and
   production-parser changes that the frozen parse inventories forbid at
   this stage.
4. **Imports are resolved by whole-program compilation.** A module
   loader (new `modload.mz`) resolves plain imports
   (`import mir_check` → functions of `mir_check.mz` callable
   unqualified, matching the runtime's direct binding) and file-path
   imports (`import mm from "path.mz"` → namespaced `mm.f(...)`),
   recursively and cycle-safe, deduplicating by canonical path. The
   merged program concatenates top-level functions (later definition
   wins on collision, runtime shadowing semantics) and orders top-level
   statements like the runtime's module-init order (imports first, then
   the main file). Lowering then sees one self-contained program —
   no bypassed validation: every merged function is lexed, parsed,
   semantically checked and lowered like the main file's own code.
5. **Aggregates (maps/arrays/method calls) were investigated to root
   cause and scoped as the Phase 4+ backend project.** The audited
   surface across the 16 core frontend modules is: builtin calls
   `push` (390 sites), `len` (244), `string` (81), `slice` (67), `ord`
   (39), `typeof` (37), `char` (9), `pop` (5), `int`/`float`/`keys`
   (small); index reads/writes on arrays and maps (parser.mz alone has
   147 sites); map/array literals; namespace-qualified adapter calls
   (`uu.u_slice`, `mm.mop_const`); and string concatenation with `+`
   plus string equality. The investigation shows a bounded typed-opcode
   profile is NOT sufficient: containers hold mixed content (AST nodes
   are maps/arrays/strings/numbers), so element reads produce values
   usable in scalar positions (string equality, concatenation, call
   arguments), which forces a dynamically-typed `Value` domain with
   runtime-dispatched ops, string coercion rules and `Value`-tolerant
   comparisons before any module can compile end to end. That is a
   self-consistent design (drafted in the Stage 7 report §remaining),
   but landing it honestly requires the normative Rust extension, the
   interchange bump, the verifier/optimizer/evaluator ports AND the
   lowering inference to move together — a Phase 4+ backend project per
   MZ_SAFE.md, not a stage-7-sized patch. Per the mission's blocker
   protocol the root cause is documented here and the work redirected
   to the completable independent workstreams; no partial profile was
   landed (a half-profile across six files would be worse than none).
6. **Loop precision extends the existing two dataflows instead of
   replacing them.** The validity must-analysis gains location
   sensitivity: a loan's termination is recorded at the exact
   instruction that ends it, and validity at a program point is proved
   per in-block order (an `end_borrow` that dominates the use on every
   path to that point no longer poisons earlier points). Join policy at
   CFG merges stays sound (intersection for must-validity); the gain is
   limited to proofs that hold on every real path, so fail-closed is
   preserved. s01–s34 verdicts must not flip; new s35+ documents pin the
   newly accepted loop shapes and the still-rejected unsafe ones.
7. **Bootstrap independence is a build-level staged migration.** The
   Makefile gains a `MOZHI_NO_FAST=1` configuration that builds the
   interpreter **without** the embedded Rust staticlib (the embedded
   native/MZX call sites degrade to explicit unavailable-errors). The
   migration is proven by building both variants and running the `.mz`
   frontend suites on the no-fast binary. Complete independence is not
   claimed — the no-fast build is step 1 of a staged migration, with the
   remaining steps (MZX/native-emit feature parity) documented.
8. **Backend integration stays behind the frozen CLI contract.** The
   driver gains v2 document verify/build paths and the pipeline keeps
   its stage/stage-stop semantics; `mzc check/build/export/verify` CLI
   shapes and exit codes do not change.

## 4. Implementation plan (order and commits)

| # | Commit | Workstream | Content |
|---|---|---|---|
| 1 | `docs: SHF stage 7 architecture and audit` | — | this document |
| 2 | `feat(mir): complete MIR v2 writer` | C | `.mz` v2 writer + v2 reader (round-trip), `mir_check.mz` v2 structural verification, driver `verify` accepts v2, `safe_test`/`mir_test` extensions |
| 3 | `feat(frontend): borrow source syntax` | A | MZ-Safe intrinsics in parser/semantic/lowering, `mir_interp.mz` executes the memory profile, end-to-end source→artifact→verify→execute tests |
| 4 | `feat(safety): improve loop dataflow precision` | E | location-sensitive loan validity (Rust normative + `.mz` port), s35+ corpus, differential rerun, s01–s34 byte-identity proof |
| 5 | `feat(frontend): module imports` | D.1 | `modload.mz` whole-program resolution, `mzc check` on all 16 core modules, merged lowering for import-free bodies |
| 6 | `feat(frontend): method calls and maps` | D.2/D.3 | bounded aggregate profile (Rust normative + `.mz` verifier/lowering/interp), dogfood `mzc build` progress |
| 7 | `feat(safety): MZ-Safe Phase 3 owned runtime` | B | engine-side checked owned-value execution (drop glue, double-drop/UAF traps) behind the documented gate policy |
| 8 | `feat(bootstrap): reduce Rust runtime dependency` | F | `MOZHI_NO_FAST=1` staged build, both-variant proof, dependency audit |
| 9 | `feat(backend): integrate self-hosted pipeline` | G | driver pipeline integration of the new profiles, MZX compatibility notes |
| 10 | `test: Stage 7 regression and differential coverage` | — | full regression sweep, new frozen cases, negative tests |
| 11 | `docs: SHF Stage 7 completion report` | — | `docs/SHF_STAGE7_REPORT.md`, `MZ_SAFE.md` + README updates |

Commit boundaries adjust to actual implementation dependencies; unrelated
work is never combined.

## 5. Test matrix (Stage 7)

- Frozen: s01–s34 verdicts byte-identical (verified live both sides);
  new s35+ documents for loop-precision shapes (valid + rejected).
- New suites: v2 writer/reader round-trip (incl. malformed v2, unknown
  opcode rejection); borrow-source end-to-end (source → build → verify →
  execute in `mir_interp`); aggregate lowering + execution; whole-program
  import resolution (16/16 `mzc check`, cycle handling, collision
  handling); owned-runtime trap suite (double drop, use after move,
  borrow-after-end at runtime); no-fast bootstrap run of the frontend
  suites.
- Negative tests for every new opcode (unknown ops in v2 documents,
  bad tags, budget overruns, ref misuse at runtime).
- Full stage 1–6 regression after every milestone; Rust
  `cargo test --workspace` after every Rust-side change.

## 6. Known constraints on claims

- Parity claims require executing both implementations (the live
  differential), never diffing frozen files alone.
- `mzc build` dogfood counts are reported as measured, per module, with
  the exact remaining blockers — no partial compile is reported as a
  success.
- Performance numbers come from reproducible scripts on this machine;
  correctness precedes speed everywhere.
