# SHF Stage 6 Audit — MZ-Safe Phase 2 (Loans, Regions) + Bootstrap Readiness

Status: **audited on the tree**, branch `feat/selfhost-mz-stage6`, base
`4dba9f1` (stage 5 tip). Every claim below was verified on this machine
during the Stage 6 git audit; nothing is taken from prior reports on trust.

## 0. Git audit results (mandatory first action, executed)

| Check | Result |
|---|---|
| remote `main` HEAD | `f1674e6` ("repoint doc-repo publishes to crossberry-in/mz-docs") — untouched |
| stage branch | `origin/feat/selfhost-mz-frontend` = `4dba9f1`; Stage 1–5 commits `de1586e..4dba9f1` all present |
| stage 5 report/audit | `docs/SHF_STAGE5_REPORT.md` (commit `4dba9f1`), `docs/SHF_STAGE5_AUDIT.md` (`90a6855`) — read in full |
| uncommitted changes | 480 files, **all file-mode noise** (sandbox umask, `100644→100755`; zero content deltas — verified with `--numstat`); `core.filemode=false` applied, nothing committed |
| parallel-agent branches | `feat/mz-safe-hybrid-roadmap` (merged via PR #17), `feat/selfhost-phase1-audit`, `feature/mz-fli-runtime`, `perf/indexed-c-env-frames`, `security/v3.1-fs-hardening`, `agent/*`, `arena/*` — none contain Stage 6 or borrow-checking work |
| `feat/selfhost-mz-stage6` | did not exist anywhere; created fresh from `4dba9f1` + isolated worktree |
| stale local state | local `main` clone had drifted behind again (sandbox recycle); stale commit re-preserved on `backup/stale-3.13.0-release`, then fast-forwarded to `origin/main` |

Baseline re-established on this machine before any change: **15/15 stage
1–5 suites pass**, 5/5 dogfood suites pass, Rust oracle builds and the
Phase 1 differential passes 15/15 byte-identically (interpreter rebuilt:
Mozhi 3.18.0, Rust 1.85.0 standalone toolchain installed at
`/home/z/my-project/rust`, outside the repo).

## 1. Existing functionality (verified, not duplicated)

### 1.1 MZ-Safe Phase 1 — ownership only, two implementations

| Side | File | Lines | Contents |
|---|---|---|---|
| Rust (normative) | `compiler/mir/src/safety/ownership.rs` | 691 | GFP solve over F1(Init)/F2(moved-history)/F4(Dropped) bitsets, `walk_with_checks` emitting MZS001/002/005/008, `elaborate_drops` |
| Rust (plumbing) | `compiler/mir/src/lib.rs` | 501 | `Type::{Number,Bool,String,Owned(Scalar)}`, `Inst::{Const..AllocOwned,Move,Drop}`, budgets, typing table, reachability, must-init, `is_memory_bearing()` gate |
| Rust (wire) | `compiler/mir/src/interchange.rs` | 1068 | v1 frozen; v2 adds `Owned:<scalar>` tags + `move`/`drop`/`alloc_owned` opcodes; strict field order; re-verify on decode |
| Rust (oracle) | `selfhost/frontend/tools/safety_oracle/` | path-dep crate | prints `<name>: accept|reject: <error>` per corpus doc |
| Mozhi (port) | `selfhost/frontend/mir_safety.mz` | 1046 | byte-identical error strings; `msf_typecheck/msf_function` (typing table), `msf_solve/msf_walk` (ownership dataflow), `msf_verify`, `msf_elaborate_drops` |
| Frozen corpus | `selfhost/frontend/parity/safety/` | 15 docs | s01–s15 + `expected.txt` captured from the Rust oracle; `documents.json` manifest |
| Differential | `selfhost/frontend/tools/run_safety_differential.py` | 89 | runs oracle + `safety_corpus_run.mz`, diffs line-by-line |

Phase 1 semantics (verified): whole-local `Owned` slots; `Move`/`Drop`/
`AllocOwned` are the only ops touching tracked slots; **any other read of
an `Owned` slot is rejected MZS008** ("implicit borrows arrive in a later
phase"). `Owned` values cannot be parameters, call arguments, or returns.

### 1.2 Self-hosted frontend (Stage 1–5)

`lexer.mz` → `parser.mz` → `semantic.mz` → `mir.mz` (lowering) →
`mir_check.mz` (structural) → `opt.mz` (O0–O3 dispatch reusing
`native/opt_*.mz` through adapter shims) → `mir_interp.mz` (reference
evaluator) → `driver.mz`/`mzc.mz` (CLI). All `.mz`, all under
`selfhost/frontend/`. The driver's `drv_verify_text` uses
`mir_check.mc_module` (structural only; safety verification is the
`msf_verify` layer exercised by the corpus runner).

### 1.3 What already exists that Stage 6 must NOT rewrite

- The Rust `verify()` pipeline and its ordering (typing → edges →
  reachability → must-init → safety) — Stage 6 extends it, never reorders.
- The Phase 1 ownership dataflow on both sides — Stage 6 adds a loan pass
  **after** it, in the same per-function order, on both sides.
- The oracle tool, differential harness, corpus manifest format, and the
  `safe_test.mz` frozen-corpus reader — Stage 6 extends them.
- `native/mir_verify.mz` (backend gate: rejects unknown opcodes by
  construction) — no change needed; new opcodes stay unknown to the
  backend, which is the documented feature-gate behavior.
- The 15 frozen documents and their verdicts — none may change.

## 2. Missing functionality (the exact Phase 2 gap)

The Rust and Mozhi verifiers have **no representation for borrows**:

1. No `Ref` type: `ty_of_name` accepts only scalars and `Owned:<scalar>`;
   the `.mz` `msf_type_ok` mirror matches it exactly.
2. No borrow opcodes: `borrow_shared`, `borrow_mut`, `read_ref`,
   `end_borrow` do not exist in `Inst`, in the interchange grammar, or in
   `msf_function`'s opcode table. A document containing them is rejected
   as `MIR001: unknown instruction op '...'` today.
3. No loan dataflow: nothing tracks loan creation, liveness, conflicts,
   or expiration; no CFG loan liveness exists on either side.
4. No region/lifetime machinery: no region budget, no escape checks
   beyond the generic typing rejections, no use-after-expiration check.
5. `MZS003`/`MZS004` are reserved but never emitted.

Consequently the diagnostic matrix of `docs/MZ_SAFE.md` §7 rows
`MZS003` (conflicting mutable/shared borrow) and `MZS004` (reference
outlives owner) are unimplemented, and Phase 2 of the MZ-Safe plan
(`MZ_SAFE.md` §5) is open.

## 3. MIR representation — the actual contract Stage 6 must fit

- Non-SSA, block/instruction form; `Function { name, params, slots,
  blocks }`; `Block { instructions, term }`; terms `Return/Jump/Branch`.
- Budgets: 256 functions/slots, 4096 blocks, 100k insts, 1024 strings.
- Typing: params and returns are `Number` only; `Call` args all `Number`.
  These three facts **define function boundaries in Phase 2**: reference
  values cannot cross them, and the checker reports that explicitly.
- Slots are typed by wire tags; a slot's tag is the type. Phase 2 adds
  wire tags, not a new structure: `Ref:Shared:<scalar>` and
  `Ref:Mut:<scalar>` (inner scalar = region containment: a ref can only
  be read into its inner scalar type).
- v1 documents stay byte-identical; every new opcode is v2-only. The
  engine/MZX/native-backend gates keep rejecting memory-bearing modules
  (`is_memory_bearing` extended to the new ops → `MZS010`), unchanged.

## 4. Rust oracle behavior (the reference Stage 6 must match byte-for-byte)

The oracle is `Module::verify()` reached through `from_interchange`
(strict parse → re-verify). Its observable behavior for the differential
is the **first** error string, formatted
`CODE: message (function 'f', block b, instruction i)` (located errors)
or `MIR001: <msg>` (pipeline-level errors). Stage 6 defines Phase 2
semantics in this verifier first, then ports the same rules to `.mz` with
identical strings, and re-freezes `expected.txt` from the oracle.

## 5. Phase 2 contract defined by this audit (single source of truth)

New wire types (v2): `Ref:Shared:Number|Bool|String`,
`Ref:Mut:Number|Bool|String`. New opcodes (v2):

| Opcode | JSON fields | Typing rule |
|---|---|---|
| `borrow_shared` | `dst`, `src`, `region` | dst `Ref:Shared:t`, src `Owned:t`, `region < 1024` |
| `borrow_mut` | `dst`, `src`, `region` | dst `Ref:Mut:t`, src `Owned:t`, `region < 1024` |
| `read_ref` | `dst`, `ref` | dst scalar `t`, ref slot `Ref:*:t` |
| `end_borrow` | `ref` | ref slot `Ref:*:*` |

Loan model (both sides implement identically):

1. **Creation** — each `borrow_*` instruction creates one loan
   `(ref_slot=dst, owner=src, mut?, region)`; a re-borrow into the same
   ref slot kills the previous loan of that slot first.
2. **Liveness (region propagation)** — a loan is live from creation to
   its ref slot's last use (`read_ref`/`end_borrow`) or explicit
   `end_borrow`, computed as classic backward may-liveness over ref
   slots; at CFG joins a loan is live if live on **any** incoming path
   (union — the sound may-analysis; the dual must-analysis would be
   unsound here; documented as the deliberate reading of "region
   intersection at joins"). An unused ref's loan dies immediately after
   its borrow (true NLL, matching Rust acceptance of
   `let b = &x; let m = &mut x;`).
3. **Conflicts (checked at each point, deterministic order = slot id)**:
   - `borrow_mut` on owner with any live loan on that owner → `MZS003`
     "conflicting mutable/shared borrow"
   - `borrow_shared` on owner with a live *mut* loan → `MZS003` (same
     message); shared+shared is legal
   - `move`/`drop`/`alloc_owned` re-init of an owner with any live loan
     on it → `MZS004` "reference outlives owner"
4. **Expiration** — `read_ref` of a ref whose loan is not live → `MZS005`
   "use of expired borrow"; `end_borrow` when no live loan → `MZS005`
   "double end of borrow".
5. **Initialization** — `borrow_*` of an owner that is Dropped → `MZS005`
   "borrow of dropped value"; not Init (Uninit/Moved/join-Maybe) →
   `MZS002` "borrow of uninitialized value" (uses the Phase 1 fact sets;
   the loan pass runs after the ownership pass in the same pipeline).
6. **Boundary validation (function-call borrowing, Phase 2 scope)** —
   `Ref` slots cannot be parameters (`MIR001: parameters must be
   Number`, existing), call arguments (`MZS004` "reference escapes into a
   call argument"), or returns (`MZS004` "reference escapes the function
   via return"). Loans survive across `call` instructions inside a
   function — that is the whole-local "valid function-call borrowing"
   case; cross-function *access* to the borrowed owner cannot occur
   because owners cannot be parameters or globals (Phase 1 constraint).
7. **Ref-handle misuse** — `copy` of a `Ref` slot → `MZS003` "copy of a
   reference is not allowed"; `move` involving a `Ref` slot → `MZS003`
   "move of a reference is not allowed"; `drop` of a `Ref` slot → `MZS003`
   "drop of a reference is not allowed; use end_borrow"; a `Ref` slot in
   a scalar position (binary operands, truthy/not/neg, print, branch
   condition) → `MZS003` "reference used as a scalar operand".
8. **Region tags** — `region ≥ 1024` → `MIR001: region id out of range`.
   Region tags are labels (they name the region in diagnostics-ready
   form); the *lifetime* is derived from loan liveness, not from the tag.
   Under this contract "region mismatch" is expressed as the
   out-of-range/unknown-region-tag case (documented, honest limitation).
9. **Phase 1 behavior is preserved exactly**: reads of `Owned` slots
   outside `move`/`drop` keep rejecting with MZS008 (frozen corpus s06/
   s07 must keep passing); the Phase 1 fact sets, fast path, drop
   elaboration, and all 15 frozen verdicts are unchanged.

Fail-closed: every unknown opcode/type remains rejected; the loan pass
runs only for functions with ref/memory ops; scalar functions take the
existing fast path. First error wins (Rust `Result` semantics), so all
diagnostics are deterministic.

## 6. Relevant source files (change map)

| File | Change |
|---|---|
| `compiler/mir/src/lib.rs` | `Type::Ref(Scalar, RefKind)`, `RefKind::{Shared,Mutable}`, `Inst::{BorrowShared,BorrowMut,ReadRef,EndBorrow}`, `reads/dst/is_memory_inst`, typing-table extensions with the §5 diagnostics, `MAX_REGIONS` |
| `compiler/mir/src/interchange.rs` | v2 parse/serialize for the 4 opcodes; `ty_of_name`/writer names for `Ref:*` tags |
| `compiler/mir/src/safety/mod.rs` | new `pub mod loans`; `check_function` orchestration (ownership → loans, shared fact sets) |
| `compiler/mir/src/safety/loans.rs` | NEW: backward ref-slot liveness solve + loan walk-with-checks implementing §5 |
| `compiler/mzx/src/lib.rs` | two match arms → `mzs010_gate()` (feature gate unchanged) |
| `selfhost/frontend/mir_safety.mz` | mirror everything: type tags, opcode table, uses/dst, typing diagnostics |
| `selfhost/frontend/loan.mz` | NEW: loan fact model + backward liveness solver (`.mz`) |
| `selfhost/frontend/region.mz` | NEW: region id/lifetime helpers (`.mz`) |
| `selfhost/frontend/borrow_check.mz` | NEW: conflict/expiration/escape walk (`.mz`), called from `mir_safety.mz` |
| `selfhost/frontend/parity/safety/` | s16+ loan corpus + regenerated `expected.txt` + manifest |
| `selfhost/frontend/safe_test.mz` | extended matrix (new suites read it as the frozen contract) |
| `selfhost/frontend/borrow_test.mz` | NEW: NLL matrix, stress, malformed MIR, large CFG |
| `selfhost/frontend/corpus_semantic_test.mz`, `selfhost_dogfood_test.mz` | add the new modules to the selfhost file lists |
| `docs/MZ_SAFE.md` | Phase 2 row → done on this branch; §9 gains the Phase 2 rule summary |
| `docs/SHF_STAGE6_REPORT.md` | NEW (final deliverable) |

Explicitly **not** changed: `driver.mz`/`mzc.mz` (CLI contract frozen in
stage 5; `mc_module` stays the structural verifier), `mir.mz` lowering
(source syntax for borrows is a later phase), `native/*.mz` backend,
engine, optimizer, all Stage 1–5 tests.

## 7. Implementation plan (order)

1. **Rust normative extension** (`lib.rs`, `interchange.rs`, `safety/`):
   types/opcodes/grammar → loans.rs → `cargo test --workspace` green →
   new Rust unit tests for the §5 matrix.
2. **Corpus**: author s16+ documents (valid + invalid per §8), run the
   oracle, freeze `expected.txt`.
3. **Mozhi port** (`loan.mz`, `region.mz`, `borrow_check.mz`,
   `mir_safety.mz`): identical strings; byte-parity against
   `expected.txt` via `safe_test.mz` + live differential.
4. **Phase E**: extended tests, dogfood, malformed MIR, large CFG,
   regression sweep of all 15 stage-5 suites.
5. **Phase F**: bootstrap readiness matrix + controlled experiment.
6. **Performance**: oracle vs port timings, large-CFG scalability.

## 8. Test matrix (Stage 6)

Frozen corpus additions (both verifiers, byte-identical verdicts):

- Valid: single immutable borrow; multiple immutable borrows; mutable
  borrow with reads through the ref; sequential mutable borrows
  (explicit end + NLL last-use forms); nested valid regions; valid
  function-call borrowing (loan across a call); valid control-flow join.
- Invalid: read during conflicting mutable borrow; write (move) during
  immutable borrow; two conflicting mutable borrows; use after loan
  expiration (`read_ref` and `end_borrow` forms); lifetime escape (owner
  moved/dropped while borrowed); invalid return reference; region id out
  of range; invalid ownership transfer (copy of a ref); conflicting
  mutable borrow across a join (one path keeps the loan live).

Suites: extended `safe_test.mz`; new `borrow_test.mz` (NLL matrix,
malformed MIR — unknown ref types, bad region ids, v1 with borrow ops,
out-of-bounds slots —, borrow stress, large-CFG scalability, drop
elaboration × loans interaction); full stage 1–5 regression; Rust
`cargo test --workspace`; live differential.

## 9. Bootstrap readiness (Phase F, audited prerequisites)

Verified on this tree: lexer/parser/AST/semantic/lowering/structural
verify/optimizer/evaluator/driver are all `.mz` and exercised by 15
suites. Code generation exists as `.mz` in `native/` (27 modules,
C-emitting backend) but targets the production pipeline, not the
self-hosted scalar one. Executable generation remains C++/Rust
toolchain-dependent (`mozhi-fast` staticlib is compiled **into** the
bootstrap interpreter itself — the interpreter binary this stage runs
`.mz` with embeds a Rust library; that is a hard bootstrap fact, not a
docs claim). The Stage 6 controlled experiment therefore targets
**compile-and-verify** self-hosting (source → artifact → verify →
execute via `mir_interp.mz`), not a compiler binary rebuilt from `.mz`
— exact blockers are listed in the Stage 6 report, not papered over.
