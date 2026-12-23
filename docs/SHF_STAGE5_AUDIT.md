# SHF Stage 5 Audit — Self-Hosting Advancement

Status: audit complete. Every claim below was verified against the working
tree on 2026-12-21 (branch `feat/selfhost-mz-frontend` @ `6fc05f1`), not taken
from prior reports. The implementation order in §8 follows the real gaps, per
the stage rule "audit first, do not blindly implement".

## 1. Verified baseline

| Item | Verified state |
|---|---|
| Branch | `feat/selfhost-mz-frontend` @ `6fc05f1` (11 commits on top of `96be1c1` = origin/main) |
| Remote | `origin/feat/selfhost-mz-frontend` at the same commit; no parallel-agent movement (ls-remote compared twice during the audit) |
| Working tree | clean; worktree `/home/z/my-project/worktrees/shf-s5` created for stage 5 |
| Bootstrap substrate | C++ interpreter rebuilt from this tree (with the embedded Rust compiler staticlib); `interpreter/build/mozhi` runs all suites |
| Stage 1–4 suites | **13/13 pass, exit 0** on this machine: lexer_test, parser_test, semantic_test, mir_test, parity_test, corpus_semantic_test, corpus_lower_test, native_parse_test, selfhost_parse_test, dogfood×4 (lexparse, semir, t1, t2) |

## 2. Component inventory (all `.mz`, measured here)

| Module | Lines | Public surface (verified) |
|---|---|---|
| `lexer.mz` | 411 | `lx_lex(src) -> [tokens, errors]`; SHX001–004 |
| `parser.mz` | 1,513 | `pa_parse(toks) -> [prog, errors]`; SHP001–009; additive stage-4 AST fields |
| `semantic.mz` | 947 | `se_check(prog)`, `se_check_with(prog, extern)` → `{ok, errors, warnings, funcs, fnorder, fnodes, stats}`; SHS001–012 |
| `mir.mz` | 1,403 | `ml_lower(prog, sem) -> {ok, errors, module}`; `ml_to_interchange(module)`; `ml_f64_bits`; SHM001–010 |
| `mir_check.mz` | 585 | `mc_module(prog)` — budgets, slot typing, edges, reachability, greatest-fixed-point must-init; **plain `import mir_check` from mir.mz** |
| `native_inventory.mz` | 69 | frozen production-parse snapshot (39 files) |

Key shape fact (verified against both `mir.mz` and `compiler/mir/src/interchange.rs`):
the in-memory frontend module map **is** the interchange JSON object shape —
`{entry, strings[], functions[{name, params, slots:[typename], blocks[{instructions, term}]}]}`,
instructions carry slot *indices*, `slots` carries *type names*. Therefore the
backend optimizer passes (which consume exactly this map) can run directly on
`ml_lower` output with no conversion and no JSON round trip.

## 3. Existing assets that constrain stage 5 (do not duplicate)

1. **Backend optimizer, already 100% `.mz`** (`native/opt_*.mz`, 499 lines):
   `ops_run(prog, level, report)` — O0–O3; constant folding (`ocf_module`),
   strength reduction (`osr_module`), DCE (`odc_module`), CFG/loop
   simplification (`olp_module`, O2+); re-verify after every pass, roll back
   to the last verified snapshot on violation. **Missing pass: copy
   propagation** (mission Phase B lists it; nothing implements it today).
2. **Backend verifier** `native/mir_verify.mz` (`mvf_module`) and model
   `native/mir_model.mz` (`mop_*`, 16 fns), `native/config.mz`
   (`mcfg_opt_rank`), `native/util.mz` (`u_*`).
3. **Production CLI contract** (`compiler/main/src/main.rs`, verified):
   `check` (source→verify→"checked"), `export` (source→interchange
   `.mir.json`), `build [-O0/-O1] [-o]`, `verify` (artifact), `CLI003`
   misuse errors, exit codes 0/1.
4. **MZ-Safe Phase 1 (Rust, normative)** `compiler/mir/src/safety/ownership.rs`
   (691 lines): whole-local states Uninit/Init/Moved/Dropped per Owned slot;
   greatest-fixed-point solve over F1/F2/F4 (256-bit facts); checks — move of
   moved/uninit/dropped (`MZS001/002/005`), double drop (`MZS005`), drop of
   moved value (`MZS005`), use of moved/uninit (`MZS001/002`), **any other
   read of an Owned slot = implicit borrow → `MZS008`** (loans are Phase 2),
   `move` with `dst==src` is a `MIR001` reject; `elaborate_drops` inserts
   `drop` before every `return` for definitely-Init tracked slots. Scalar-only
   functions take a fast path (`has_memory` → `Ok`).
5. **Interchange v2 format** (`interchange.rs`, verified): version 2 adds slot
   types `"Owned:Number|Bool|String"` (non-nested; anything else is an unknown
   type) and opcodes `{"op":"move","dst","src"}`, `{"op":"drop","slot"}`,
   `{"op":"alloc_owned","dst","type"}`. `Module::verify()` runs ownership
   checks on memory-bearing functions.
6. **MZ-Safe feature-matrix gap (docs/MZ_SAFE.md §6)**: the Mozhi side
   "rejects memory-bearing MIR by construction (unknown opcode / unknown type
   tag) until the Phase 2 port". This is the concrete Phase C deliverable for
   the SHF frontend: the Phase-1 rules have **no `.mz` implementation yet**.

## 4. Runtime constraints discovered (verified by probes, not docs)

1. Plain imports (`import name`) resolve **relative to the process CWD**
   (`./<name>.mz`, `./.mozhi/libs/…`, `./mozhi_modules/…`, `./src/…`):
   `selfhost/frontend` suites only work with CWD=`selfhost/frontend`;
   `native/*` modules only with CWD=`native/` (the production differential
   runner `tests/native_mz_backend_test.py` always sets `cwd=native`).
2. File-path imports (`import ns from "rel/path.mz"`) resolve **relative to
   the importing script's directory** — location-independent — and bind as a
   namespace (`ns.member`).
3. Consequence: a script in `selfhost/frontend` can reach the backend passes
   only through (a) editing the production `native/*.mz` imports (rejected —
   cross-cutting production change on a feature branch), or (b) a thin
   **adapter shim** in `selfhost/frontend` named `mir_model.mz` / `util.mz`
   that forwards to the real modules via file-path imports. The passes use
   only 7 `mop_*` functions and nothing from `util` (grep-verified), so the
   shims are small and the algorithms stay single-sourced in `native/`.
4. Language/runtime facts the design relies on: `assert_eq` is a builtin
   (exit status reflects failures); `args()` provides script argv;
   `json.parse`/`json.stringify` and `fs.read`/`fs.write` are auto-bound;
   `let x` without an initializer is a **parse error** — so a source-level
   "use of uninitialized local" (MZS002-class) has no trigger in this grammar;
   uninitialized-read rejection genuinely lives at the MIR level
   (`mc_must_init`, already present).

## 5. Gap analysis per mission phase

### Phase A — compiler driver (real gap: no driver exists)
- The stage-4 pipeline is five hand-written import lines in each test; there
  is no single entry point, no file→artifact path, no unified diagnostic
  list, no exit-code contract.
- Scope: `selfhost/frontend/driver.mz` — `drv_compile_source(src, name)`
  (lex→parse→semantic→lower, stages labeled, all diagnostics
  `[code, message, line, col]`, source locations preserved end to end),
  `drv_build_file(path, opts)` (read, compile, optional optimize, verify,
  write `<name>.mir.json`), `drv_verify_text(text)` (interchange JSON →
  structural + ownership verification). CLI: `selfhost/frontend/mzc.mz`
  mirroring the production verbs `check|export|build|verify` with `-o`,
  `-O0..-O3`, `CLI003`-style misuse errors and exit codes 0/1/2.
- Driver imports must be file-path imports so the driver itself is
  location-independent.

### Phase B — MIR optimizer (real gap: copy propagation; no frontend integration; no equivalence harness)
- Constant folding, strength reduction, DCE, CFG simplification: **reuse
  from `native/` via the adapter shims — no reimplementation.**
- Copy propagation: **new pass** `selfhost/frontend/opt_copy_prop.mz`
  (`ocp_module`, functional style, conservative rules: block-local
  copy→source rewriting plus a function-wide rule when the source slot has a
  single definition and is never redefined; the function-wide rule is what
  makes the subsequent DCE actually remove copies across blocks).
- Frontend dispatcher `selfhost/frontend/opt.mz` (`oft_run`): levels
  O0–O3 mirroring `native/opt_passes.mz` level semantics, but verifying with
  the frontend's own `mc_module` after every pass (self-contained, no backend
  verifier dependency), rollback semantics identical.
- Equivalence validation: **new** `selfhost/frontend/mir_interp.mz` — a
  reference scalar-MIR evaluator in `.mz` (const/copy/binary/truthy/not/neg/
  call/print, return/jump/branch, step budget). `opt_equiv_test.mz` then
  proves three-way equivalence: interpreter running the *source* ≡ evaluator
  on the O0 module ≡ evaluator on the O1/O2/O3 modules, across the parity
  programs and scalar-lowering corpus files. This is the "validate semantic
  equivalence" requirement and doubles as the first Mozhi-implemented
  execution engine for MIR.

### Phase C — MZ-Safe (real gap: Phase-1 rules exist only in Rust)
- Port the Phase-1 ownership verifier to `.mz`:
  `selfhost/frontend/mir_safety.mz` (`msf_*`): type-tag validation
  (`Number|Bool|String|Owned:<scalar>`, nested-`Owned` rejected), v2 opcode
  typing, tracked-slot GFP solve (F1/F2/F4 as boolean slot arrays; the
  language has no 256-bit integers), walk-with-checks emitting the exact
  ownership.rs message texts and MZS codes, terminator implicit-borrow guard,
  plus `msf_elaborate_drops` (drop elaboration before returns, re-verified).
- The verifier is *additive*: `mc_module` (v1 scalar) behavior is unchanged;
  v2 verification is a separate entry point (`msf_verify`), matching the
  compatibility contract in `docs/MZ_SAFE.md` §8 (v1 documents and behavior
  are never reinterpreted).
- Tests (`safe_test.mz`): hand-built interchange-v2 documents covering the
  accept/reject matrix (valid move/drop flow, double drop, use after move,
  use of uninit, drop of moved value, implicit-borrow reads via copy/binary/
  print/return/branch, scalar fast path, nested owned type reject,
  elaborate→verify round trip).
- Differential oracle: `tools/safety_oracle.rs` — a zero-dependency cargo
  binary linking `compiler/mir` (offline build verified possible: the crate
  has no [dependencies]) that runs the **Rust** verifier over the same frozen
  v2 JSON corpus; `tools/run_safety_differential.py` compares Rust verdicts
  with the `.mz` verdicts (same pattern as stage 4's `tools/prod_dump.cpp`
  production-parse oracle). The `.mz` suite itself runs against the frozen
  corpus + frozen expected verdicts and never needs cargo.
- Explicitly out of scope (documented, not silently skipped): loans/regions
  (Phase 2, NLL), GC (Phase 4), unsafe/FFI (Phase 5), and any claim of
  Rust-equivalent guarantees. Borrowing *validation* in the source language
  does not exist yet because the language has no borrow syntax; what lands
  here is the MIR-level contract the future syntax must satisfy.

### Phase D — self-hosting (real gap: pipeline not exercised end-to-end on files)
- `selfhost_pipeline_test.mz`: for every parity program and scalar corpus
  program — driver build → artifact written → artifact re-read and verified →
  optimized variants → evaluator equivalence → (where the interpreter can run
  the source) three-way output equality. This is the self-hosting regression
  test the mission asks for.
- Dogfood extension: `driver.mz`, `opt.mz`, `opt_copy_prop.mz`,
  `mir_interp.mz`, `mir_safety.mz` and the adapters must parse themselves and
  pass `se_check` on their own sources (extended dogfood parts).
- Dependency-reduction honesty note (goes in the report): the C++ interpreter
  remains the execution substrate and the Rust scalar toolchain remains the
  frozen-oracle exporter; stage 5 reduces neither yet — it completes the
  first Mozhi-implemented *pipeline* (compile→verify→optimize→execute MIR),
  which is the substrate the bootstrap (roadmap Phase 4) will consume.

## 6. Compatibility commitments (checked per commit)

1. All 13 stage 1–4 suites must still pass, exit 0, unchanged sources.
2. Frozen inventories/oracles untouched (`native_inventory.mz`,
   `parity/oracle/*`): parser/lexer sources not modified in stage 5.
3. `native/*.mz` production backend sources untouched.
4. Nothing merges to `main`; only `feat/selfhost-mz-frontend` is pushed; no
   releases; no file-mode/EOL-only noise (worktree `core.filemode` handling).

## 7. Risks

- Adapter shims shadow the names `mir_model`/`util` in the frontend CWD;
  acceptable (nothing else in the frontend uses those names) but documented.
- The evaluator (`mir_interp.mz`) must implement exact f64 semantics using
  the same arithmetic the interpreter gives `.mz` (doubles); string
  formatting differences between `echo` in source and evaluator output are
  handled by comparing *module-level* observable sequences (print payloads
  normalized through `string()`), not raw text.
- `msf_*` performance: boolean-array facts over ≤256 slots × ≤4096 blocks is
  fine at corpus scale; budgets enforced before solving.

## 8. Implementation order (adjusted from the real gaps)

1. `SHF_STAGE5_AUDIT.md` (this document) — commit alone.
2. Adapter shims (`mir_model.mz`, `util.mz`) + adapter reuse test.
3. Copy propagation pass + frontend dispatcher (`opt_copy_prop.mz`,
   `opt.mz`, `opt_test.mz`) — mission Phase B.
4. Reference evaluator + equivalence harness (`mir_interp.mz`,
   `opt_equiv_test.mz`) — Phase B validation.
5. Compiler driver + CLI (`driver.mz`, `mzc.mz`, `driver_test.mz`) —
   Phase A (after B so `build -O` exists on day one).
6. MZ-Safe Phase-1 port + differential oracle (`mir_safety.mz`,
   `safe_test.mz`, `tools/`) — Phase C.
7. Pipeline/dogfood/corpus integration tests — Phase D.
8. Docs (README, policy table, `SELFHOST_STAGE5_REPORT.md`) + performance
   measurements.
