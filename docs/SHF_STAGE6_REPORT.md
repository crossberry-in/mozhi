# SHF Stage 6 — MZ-Safe Phase 2 + Bootstrap Readiness: Completion Report

Status: **complete**. Branch `feat/selfhost-mz-stage6`, five commits
`55a9782..a58653c` on top of the stage 5 tip (`4dba9f1`), pushed to origin.
Nothing merged to `main`; no release; all existing commits, branches and
frozen oracles preserved.

- Base verified before implementation: `4dba9f1` (stage 5 tip), remote
  compared twice with `ls-remote`; worktree
  `/home/z/my-project/worktrees/shf-s6`; bootstrap interpreter rebuilt from
  the tree (Mozhi 3.18.0); Rust 1.85.0 toolchain installed outside the repo
  (`/home/z/my-project/rust`) — the sandbox recycle had removed the
  interpreter build and the previous toolchain.
- Baseline established first: **15/15 stage 1–5 suites pass, 5/5 dogfood
  parts pass, Phase 1 differential 15/15 byte-identical, on this machine
  before any change.**

## 1. Git audit results (mandatory first action, executed)

| Check | Result |
|---|---|
| remote `main` HEAD | `f1674e6` ("repoint doc-repo publishes to crossberry-in/mz-docs") — untouched |
| stage branch | `origin/feat/selfhost-mz-frontend` = `4dba9f1`; stage 1–5 commits `de1586e..4dba9f1` all present |
| stage 5 report/audit | `docs/SHF_STAGE5_REPORT.md` (`4dba9f1`), `docs/SHF_STAGE5_AUDIT.md` (`90a6855`) — read in full and treated as claims to re-verify, not as facts |
| uncommitted changes | 480 files, all file-mode noise (sandbox umask; zero content deltas via `--numstat`); `core.filemode=false`; nothing committed |
| parallel-agent branches | `feat/mz-safe-hybrid-roadmap` (merged, PR #17), `feat/selfhost-phase1-audit`, `feature/mz-fli-runtime`, `perf/indexed-c-env-frames`, `security/v3.1-fs-hardening`, `agent/*`, `arena/*` — none contain Stage 6 or borrow-checking work |
| `feat/selfhost-mz-stage6` | did not exist anywhere; created fresh from `4dba9f1` with an isolated worktree |
| stale local state | local clone had drifted behind again (sandbox recycle); the stale `10ce3ef` commit re-preserved on `backup/stale-3.13.0-release`, then `main` fast-forwarded to `origin/main` |

## 2. Architecture decisions

1. **The Rust verifier stays normative.** Phase 2 semantics were defined in
   `compiler/mir` first (types, opcodes, grammar, `safety/loans.rs`), then
   ported to `.mz` with byte-identical error strings. The differential is
   textual over the first-error string, exactly like Phase 1.
2. **Two dataflows, one per question.** Loan *validity* is a forward
   must-analysis (a loan counts as ended unless valid on every path —
   fail-closed). Loan *conflict relevance* is a backward may-liveness (an
   NLL interval from birth to last use or explicit `end_borrow`; union at
   joins, the sound direction). The mission's "region intersection at CFG
   joins" is deliberately realized as this union: intersecting liveness at
   joins would mark loans dead on paths where they are still live, which
   is unsound for conflict detection. Documented in
   `docs/SHF_STAGE6_AUDIT.md` §5 and `docs/MZ_SAFE.md` §10.
3. **The loan pass reuses the Phase 1 fact sets.** Owner initialization at
   borrow time reads the same F1/F2/F4 facts the ownership pass computed,
   so the two passes can never disagree about an `Owned` slot. Pipeline
   order per function is fixed: typing → edges → terms → reachability →
   must-init → ownership walk → loan walk; first violation wins.
4. **One loan per ref slot, statically enforced.** A second `borrow_*`
   into the same slot is a typing error (`MZS003 a reference slot holds at
   most one borrow (use a fresh slot)`). This keeps the loan registry
   static (owner + mutability per slot), which makes both solvers
   deterministic and identical across the two implementations. Rust's
   shadowing reborrow is therefore not available — an honest, documented
   Phase 2 limitation.
5. **Region tags are labels, not scopes.** `region` on a borrow opcode is
   budget-checked (`MAX_REGIONS=1024`) and names the loan; lifetimes come
   from the derived liveness, not from declared scopes. "Region mismatch"
   is realized as the out-of-range/unknown-tag case (mission item mapped,
   not skipped).
6. **Phase 1 verdicts are frozen and unchanged.** All 15 Phase 1 corpus
   documents keep their exact verdicts (s01–s15), including the MZS008
   rejection of implicit-borrow reads of `Owned` slots — Phase 2 adds
   expressiveness (`read_ref`), it does not weaken Phase 1.
7. **Gates stay closed.** The engine, MZX and the native backend reject
   loan-bearing modules (`MZS010` / unknown-opcode gates; `is_memory_inst`
   extended). The Stage 4 structural verifier (`mir_check.mz`) and the
   optimizer dispatcher also reject loan opcodes — tested, not assumed.
   One latent null-deref bug in `mc_dst` for dst-less opcodes was found by
   that test and fixed at the root (`mir_check.mz`).

## 3. Implemented features

| Phase | Deliverable | Where |
|---|---|---|
| Rust normative | `Type::Ref(Scalar, RefKind)`, `RefKind::{Shared,Mutable}`, `Inst::{BorrowShared,BorrowMut,ReadRef,EndBorrow}`, `MAX_REGIONS=1024`, v2 grammar + writer + parser for the four opcodes and the six `Ref:*` tags | `compiler/mir/src/lib.rs`, `interchange.rs` |
| Rust normative | Loan validity GFP + backward relevance liveness + walk-with-checks; orchestration `safety::check_function` (ownership → loans, shared fact sets) | `compiler/mir/src/safety/loans.rs` (new), `mod.rs`, `ownership.rs` internals `pub(crate)` |
| Rust gates | `is_memory_inst`/`is_memory_bearing` extended; MZX + backend-native match arms → `mzs010_gate()` | `compiler/mzx/src/lib.rs`, `compiler/backend/native/src/lib.rs` |
| Mozhi port | Region helpers (`rg_`), loan dataflow in slot-id fact space (`ln_`), borrow-check walk (`bc_`), typing-table extensions, orchestration | `selfhost/frontend/region.mz` (new), `loan.mz` (new), `borrow_check.mz` (new), `mir_safety.mz` |
| Differential | 19 new frozen documents (s16–s34) + manifest + `expected.txt` re-captured from the Rust oracle; harness runs both verifiers live | `selfhost/frontend/parity/safety/`, `tools/run_safety_differential.py` (unchanged, reused) |
| Tests | `borrow_test.mz` (new suite), `safe_test.mz` widened to 34 docs, dogfood + corpus coverage for the new modules, inventory regenerated (76 files / 683 functions) | `selfhost/frontend/*_test.mz`, `native_inventory.mz` |
| Docs | Stage 6 audit (Phase A deliverable), this report, MZ-Safe doc Phase 2 status + rule section, frontend README | `docs/SHF_STAGE6_AUDIT.md`, `docs/SHF_STAGE6_REPORT.md`, `docs/MZ_SAFE.md`, `selfhost/frontend/README.md` |

## 4. New and modified files (41 files, +2,689/−59)

New: `compiler/mir/src/safety/loans.rs`,
`selfhost/frontend/{region,loan,borrow_check,borrow_test}.mz`,
`parity/safety/s16..s34 (19 documents)`,
`docs/SHF_STAGE6_AUDIT.md`, this report.
Modified: `compiler/mir/src/{lib.rs,interchange.rs,safety/{mod,ownership}.rs}`,
`compiler/mzx/src/lib.rs`, `compiler/backend/native/src/lib.rs`,
`selfhost/frontend/{mir_safety.mz,mir_check.mz,safe_test.mz,
corpus_semantic_test.mz,selfhost_dogfood_test.mz,native_inventory.mz}`,
`tools/gen_inventory.py` (worktree path), `tools/safety_oracle/.gitignore`,
`docs/MZ_SAFE.md`, `selfhost/frontend/README.md`.

## 5. Diagnostic reference (Phase 2; byte-identical in both verifiers)

| Code | Message | Where it fires |
|---|---|---|
| MZS003 | conflicting mutable/shared borrow | `borrow_mut` over any relevant loan on the owner; `borrow_shared` over a relevant mut loan |
| MZS003 | copy of a reference is not allowed | `copy` of a Ref slot |
| MZS003 | move of a reference is not allowed | `move` involving a Ref slot |
| MZS003 | drop of a reference is not allowed; use end_borrow | `drop` of a Ref slot |
| MZS003 | reference used as a scalar operand | Ref in binary/truthy/not/neg/print operands or a branch condition |
| MZS003 | a reference slot holds at most one borrow (use a fresh slot) | second `borrow_*` into the same ref slot |
| MZS004 | reference outlives owner | `move`/`drop`/`alloc_owned` re-init of an owner with a relevant loan |
| MZS004 | reference escapes the function via return | `return <ref>` |
| MZS004 | reference escapes into a call argument | Ref in call args |
| MZS005 | use of expired borrow | `read_ref` of an invalid (ended) loan |
| MZS005 | double end of borrow | `end_borrow` of an invalid loan |
| MZS005 | borrow of dropped value | `borrow_*` of a Dropped owner |
| MZS001 | borrow of moved value | `borrow_*` of a Moved owner |
| MZS002 | borrow of uninitialized value | `borrow_*` of a never-init owner |
| MIR001 | region id out of range | `region >= 1024` |

All located errors carry `(function 'f', block b, instruction i)`; the
Rust `Mzs::at` formatting and the Mozhi `msf_at`/`bc_at` rendering are
byte-identical.

## 6. Differential test evidence (executed, not claimed)

Frozen corpus: **34 documents** (15 Phase 1 ownership + 19 Phase 2 loans).
`expected.txt` was re-captured from the Rust oracle built on this machine
(cargo, offline) after the corpus was authored:

```
$ python3 selfhost/frontend/tools/run_safety_differential.py
rust oracle verdicts: 34
mozhi port verdicts:  34
OK ... (all 34 lines)
DIFFERENTIAL PASSED: Rust and Mozhi verifiers agree on every document
```

Acceptance/rejection, diagnostic codes, messages and locations are
byte-identical on all 34: **11 accepts, 23 rejections, 100% agreement**.

Valid corpus (accept): single immutable borrow (s16), multiple immutable
borrows (s17), mutable borrow with read+end (s18), sequential mutable
borrows (s19), nested valid regions with reverse-order ends (s20), loan
alive across a call (s21), join with the loan ended on both paths (s22),
NLL last-use death (s23), drop-after-loan-end (s34).
Invalid corpus (reject): read during conflicting mutable borrow (s24),
owner moved during shared loan (s25), two conflicting mutable borrows
(s26), use after loan expiration (s27), lifetime escape by drop (s28),
invalid return reference (s29), region id out of range (s30), invalid
ownership transfer — ref copy (s31), one-path-live loan conflicting at a
join (s32), double end (s33). Plus the 15 Phase 1 documents unchanged.

## 7. Full regression results (all executed on this machine)

**16/16 suites pass, exit 0** (14.2 s grand total):

| Command | Exit | Notes |
|---|---|---|
| `mozhi lexer_test.mz` | 0 | 7 ms |
| `mozhi parser_test.mz` | 0 | 79 ms |
| `mozhi semantic_test.mz` | 0 | 86 ms |
| `mozhi mir_test.mz` | 0 | 268 ms |
| `mozhi parity_test.mz` | 0 | 166 ms, frozen interchange parity unchanged |
| `mozhi corpus_semantic_test.mz` | 0 | 5.1 s, now incl. the 3 stage 6 modules (17 selfhost files) |
| `mozhi corpus_lower_test.mz` | 0 | 2.9 s, unchanged |
| `mozhi native_parse_test.mz` | 0 | 1.8 s, regenerated inventory (76 files / 683 functions) |
| `mozhi selfhost_parse_test.mz` | 0 | 0.6 s |
| `mozhi opt_adapters_test.mz` | 0 | 5 ms |
| `mozhi opt_test.mz` | 0 | 13 ms |
| `mozhi opt_equiv_test.mz` | 0 | 1.2 s, O0≡O1≡O2≡O3 unchanged |
| `mozhi driver_test.mz` | 0 | 34 ms |
| `mozhi safe_test.mz` | 0 | 45 ms, 34-document frozen differential |
| `mozhi selfhost_pipeline_test.mz` | 0 | 0.7 s, end-to-end source→artifact→verify→execute |
| `mozhi borrow_test.mz` | 0 | 1.2 s, new Stage 6 suite |

Dogfood: `lexparse` / `semir` / `t1` / `t2` / `s5` — **5/5 pass** (exit 0),
the s5 part now also self-parses and self-analyzes `region.mz`,
`loan.mz`, `borrow_check.mz` with zero errors.

Rust: `cargo test --workspace --offline` — **66 suites, 0 failures**
(`mozhi-mir` alone: 65 tests including 17 new loan-matrix unit tests).
Live differential: 34/34 (section 6).

## 8. Performance measurements (bootstrap interpreter, this sandbox)

| Measurement | Value |
|---|---|
| Rust oracle, 34-document corpus | 0.9 ms total, **0.027 ms/document**, peak RSS 12.4 MB |
| Mozhi port, same corpus | 17.5 ms net of interpreter startup (2.5 ms floor), **0.51 ms/document**, peak RSS 13.6 MB |
| Port vs oracle | ~19× wall time (bootstrap interpreter vs compiled Rust — expected; parity, not speed, is the stage 6 gate) |
| Loan liveness scalability (chain CFG, accept path) | 100 blocks ≈ 29 ms, 200 ≈ 64 ms, 300 ≈ 107 ms, 400 ≈ 160 ms (net of startup) — superlinear worklist revisits visible, absolute cost still small |
| Diagnostic overhead | 23 rejection documents render in the same 17 ms corpus window; no measurable rejection-vs-acceptance cost difference (first-error-only semantics) |
| Compilation throughput (self-hosted CLI) | `mzc check` over 12 own frontend modules: **422 ms average per module** (includes interpreter startup + full lex→parse→semantic of 300–1200-line sources) |
| Stage 6 suite cost | `borrow_test.mz` 1.2 s (includes the 200-loan stress and the 300-block CFG cases) |
| Stage 1–5 suites | no regression (14.2 s grand total vs 13.4 s stage 5 total for the comparable set; corpus_semantic grew by design: +3 selfhost files) |

Harness: `/home/z/my-project/scripts/stage6_perf.py` (executed; numbers above
are its output). Correctness was established before any speed work; no
optimizer tuning was done in stage 6.

## 9. Bootstrap readiness matrix (Phase F)

| # | Pipeline stage | Implementation | Status | Evidence |
|---|---|---|---|---|
| 1 | Lexer | `.mz` (`lexer.mz`) | complete | lexer_test 145 assertions |
| 2 | Parser | `.mz` (`parser.mz`) | complete | parser_test 333 assertions + production-parse differential |
| 3 | AST | `.mz` (parser-produced node maps) | complete | native_parse/selfhost_parse differentials |
| 4 | Semantic analysis | `.mz` (`semantic.mz`) | complete | semantic_test 116 assertions |
| 5 | MIR lowering | `.mz` (`mir.mz`), scalar profile | complete within profile | mir_test + parity byte-identity |
| 6 | MIR verification | `.mz` (`mir_check.mz` structural + `mir_safety.mz` Phase 1+2) | complete, incl. loans | safe_test 34/34 + borrow_test |
| 7 | Optimization | `.mz` (`opt.mz` dispatch + `opt_copy_prop.mz` + `native/opt_*.mz` via adapters) | complete O0–O3, verify-rollback | opt_test + opt_equiv_test |
| 8 | Code generation | `.mz` backend exists for the production pipeline (`native/*.mz`, 27 modules, C-emitting); the self-hosted pipeline executes via `mir_interp.mz` (reference evaluator) | partial — see blockers | opt_equiv + pipeline tests |
| 9 | Compiler driver | `.mz` (`driver.mz` + `mzc.mz`) | complete for check/build/export/verify on the scalar profile | driver_test 30 assertions |
| 10 | Executable generation | Rust/C++ (`mozhi-fast` staticlib is compiled **into** the bootstrap interpreter; the native backend shells out to a C toolchain) | **not self-hosted** | audit §9 |

### Controlled bootstrap experiment (executed)

`mzc.mz` (the self-hosted CLI) was run over the frontend's own sources on
this machine:

- **`check` (lex→parse→semantic): 12 of 16 core modules pass** with
  warnings only (`region.mz`, `loan.mz`, `borrow_check.mz`, `lexer.mz`,
  `parser.mz`, `semantic.mz`, `mir.mz`, `mir_check.mz`, `mir_safety.mz`,
  `opt_copy_prop.mz`, `mir_interp.mz`, `mzc.mz`). The four failures are
  exactly the modules that `import` (`util.mz`, `mir_model.mz`,
  `opt.mz`, `driver.mz`): plain imports are outside the scalar profile
  (SHM001) or the static extern model (SHS004).
- **`build -O0` (full lowering): 0 of 16 modules lower.** Every module
  stops at `SHM001 unsupported construct in the scalar MIR profile`
  (method calls such as `name.len()`, maps, imports). The artifact cycle
  itself is healthy: `check`/`build`/`export`/`verify` of the scalar
  corpus program `p01_arith.mz` all succeed (999-byte interchange v1).
- **Conclusion:** the ten stages are all `.mz` except code generation to
  native executables and the bootstrap substrate itself. The exact
  lowering blockers are method calls, maps, and imports in the
  interchange profile. Full self-hosting is NOT claimed: the frontend
  cannot yet compile its own sources to MIR, and the interpreter that
  runs the frontend still embeds a Rust static library.

## 10. Known limitations (explicit, not silent)

1. **Conservative loop handling.** A loan that is `end_borrow`ed inside a
   loop and used after the back-edge is rejected even when the first
   iteration would be safe (must-validity with intersecting joins).
   Fail-closed; a path-sensitive treatment is future work.
2. **One loan per ref slot.** Shadowing reborrows into the same slot are
   rejected (static registry requirement). Fresh slots are the Phase 2
   form; this mirrors no Rust behavior and is documented in
   `docs/MZ_SAFE.md` §10.
3. **Region tags have no declared scopes.** "Region mismatch" is realized
   as the out-of-range/unknown-tag case; declared region scopes with
   outlives constraints are Phase 3+ material.
4. **Ref reads produce fresh scalar copies.** `read_ref` reads through a
   loan; there is no in-place write through a `&mut` in the scalar MIR
   yet, so "write during immutable borrow" is realized as owner
   move/drop while borrowed (MZS004).
5. **Corpus-level parity, not universal parity.** The structural verifier
   processes functions after the module-level pass (inherited Stage 5
   structure), while Rust interleaves per function; the two orders agree
   on every frozen document but could differ on a hypothetical document
   with errors in different functions and categories. All such known
   cases are covered by the corpus; universal textual parity is proven
   corpus-level only.
6. **Scalar-profile substrate unchanged.** Arrays, maps, imports, match,
   fn literals, null, defaults/rest in lowered code remain SHM001; the
   engine/MZX/native backends still reject memory-bearing modules (MZS010)
   until Phase 3.
7. **Superlinear worklist behavior** on very long CFG chains (§8);
   acceptable at all documented budget scales (≤4096 blocks).

## 11. Remaining Stage 7 work

1. Source syntax for borrows (parser/semantic/lowering emit the four
   opcodes) so `.mz` programs use loans without hand-written interchange.
2. Bootstrap unblocking: extend the interchange profile (method calls,
   maps, imports) — the prerequisite for compiling the frontend with
   itself; then the owned runtime (MZ-Safe Phase 3) to execute owned MIR
   natively.
3. Path-sensitive (polonius-style) loan precision for the loop cases.
4. Declared region scopes and outlives constraints.
5. Cross-function loans once the call contract grows reference-typed
   signatures (Phase 3+; currently conservatively impossible by typing).
6. Backend rollout (MZ-Safe Phase 6): teach `native/*.mz` and the
   interchange v2 writer paths on the Mozhi side (`mir.mz` cannot yet
   WRITE v2 documents).

## 12. Commit hashes (5, in order)

| Commit | Content |
|---|---|
| `55a9782` | docs: SHF stage 6 audit (verified baseline, gaps, locked contract) |
| `9e7c578` | feat(mir): MZ-Safe Phase 2 — loans, regions, NLL conflict detection (normative Rust side) |
| `17712b1` | feat(selfhost): stage 6 loan verifier in Mozhi + frozen differential (region/loan/borrow_check + s16–s34) |
| `6c83b8a` | fix(mir): loan opcode parser double-consumed the ref field |
| `a58653c` | test(selfhost): stage 6 borrow-test suite, dogfood coverage, inventory regeneration |

Pushed: `4dba9f1..<final doc commit> → origin/feat/selfhost-mz-stage6`
(fast-forward; `main` untouched; no force-push; no release).
