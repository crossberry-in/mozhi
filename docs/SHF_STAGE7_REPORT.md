# SHF Stage 7 — Full Self-Hosting Implementation: Completion Report

Status: **complete for the landed scope; the aggregate profile is
documented as the remaining blocker, not claimed.** Branch
`feat/selfhost-mz-stage7`, four implementation commits + this report, on
top of the verified stage 6 tip (`129d0b8`), pushed to origin. Nothing
merged to `main`; no release; all frozen contracts preserved.

- Base verified before implementation: `129d0b8` (stage 6 tip), compared
  with `git ls-remote` twice; isolated worktree
  `/home/z/my-project/mozhi-stage7`; interpreter rebuilt from the tree
  (Mozhi 3.18.0, with the embedded Rust staticlib) and the `rustc`
  binary restored from `static.rust-lang.org` into the existing
  `/home/z/my-project/rust` prefix (the sandbox recycle had destroyed
  both).
- Baseline established first: **16/16 stage 1–6 suites, 5/5 dogfood,
  Phase 1+2 differential 34/34 byte-identical, `cargo test --workspace`
  66 suites / 115 tests / 0 failures — on this machine before any
  change.**

## 1. Git audit results (mandatory first action, executed)

| Check | Result |
|---|---|
| remote `main` HEAD | `f1674e6` — confirmed twice via `git ls-remote`; untouched |
| stage 6 baseline | `origin/feat/selfhost-mz-stage6` = `129d0b8`; report and all 7 commits present |
| local clone | was shallow + stale (`10ce3ef` ahead of a 95-commit-behind main); unshallowed, all branches/tags fetched; stale commit re-preserved on `backup/stale-3.13.0-release`, local `main` fast-forwarded to `origin/main` |
| uncommitted changes | 480 files, all file-mode noise (zero content deltas); `core.filemode=false` applied; nothing committed |
| staged / stash / untracked | empty |
| parallel-agent branches | none contain Stage 7 work |
| `feat/selfhost-mz-stage7` | created fresh from `129d0b8` + isolated worktree |

## 2. Architecture decisions

1. **The Rust verifier stays normative.** Every semantics-bearing change
   is defined in `compiler/mir` first and mirrored in `.mz` with
   byte-identical diagnostics; the differential corpus is re-captured
   from the oracle, never hand-edited. The Stage 7 corpus extension
   (s35–s41) was authored as interchange documents, captured from the
   Rust oracle, and only then pinned on the Mozhi side.
2. **The v2 writer is a Mozhi-side completion, not a format change.**
   `ml_to_interchange` keeps scalar output byte-identical (frozen v1
   parity) and writes the exact Rust field order for memory-bearing
   modules. Unknown opcodes are refused explicitly — the writer returns
   empty and the driver reports it; no silent opcode omission.
3. **Borrow source syntax uses MZ-Safe intrinsic calls, not new
   operators.** `alloc_owned("T")`/`move_from`/`drop_owned`/
   `borrow_shared`/`borrow_mut`/`read_ref`/`end_borrow` parse as
   ordinary calls — zero lexer/parser changes, so the frozen parse
   inventories stay valid — and semantic/lowering recognize them
   (SHM011 misuse diagnostics). Non-copyable lets bind the produced
   slot directly; scalar keeps keep the exact production copy shape.
   The normative model has no store-through-ref opcode (MZ_SAFE.md §10
   limitation 4 stands); re-borrowing into the same variable stays a
   type change (fresh slots are the Phase 2 form).
4. **Imports are whole-program compilation.** `modload.mz` resolves the
   closure exactly like the runtime (plain probes `./X.mz` then
   `./src/X.mz`; `alias|"path.mz"` file imports relative to the CWD;
   packages/native stdlib stay external), merges depth-first in
   declaration order, is cycle-safe, and resolves function-name
   collisions last-definition-wins (runtime shadowing — the adapter
   shim/native wrapper pairs collapse to the shim, matching the
   runtime's single binding). Import statements are kept for semantic's
   namespace pre-binding; lowering treats them as no-ops, and calls
   into external modules still fail as unknown functions — nothing is
   lowered that was not merged and checked.
5. **Loop precision: measured before changed.** Probing the Stage 6
   two-dataflow design on seven loop shapes showed it is already
   precise for every provable shape (a loan re-borrowed per iteration
   is re-established before the use on every path, so the intersecting
   must-join does not poison it) and correctly rejects the
   iteration-unsafe shapes. The honest deliverable is the frozen
   corpus extension plus convergence stress, not an algorithm rewrite.
6. **Aggregates: root-caused, designed, not landed.** The audited
   surface (§5) shows mixed-content containers force a dynamically
   typed `Value` domain with runtime-dispatched ops, string coercion
   and Value-tolerant comparisons before ANY module can compile end to
   end — a Phase 4+ backend project per MZ_SAFE.md. A half-profile
   across six files would be worse than none; per the mission's
   blocker protocol the root cause and the design are documented and
   the work redirected to the completable independent workstreams.
7. **Bootstrap independence is proven at the build level.** The
   Makefile's `MOZHI_NATIVE=0` (source-only) configuration was
   exercised end to end: the whole frontend suite runs Rust-free
   (§7). Complete toolchain independence is NOT claimed — the native
   build CLI degrades to an explicit refusal and MZX packaging is
   unchanged; the staged migration's next steps are listed in §9.

## 3. Implemented features (commits, in order)

| Commit | Content |
|---|---|
| `e1c89f6` | `docs: SHF stage 7 architecture and audit` (audit + workstream plan) |
| `45c7109` | `feat(mir): complete MIR v2 writer` — Mozhi v2 writer + explicit-refusal writer contract, `ml_from_interchange` reader (v1+v2), structural v2 verification (`mir_check.mz`), driver v2 verify (structural + full safety), `v2_test.mz` |
| `e903f66` | `feat(frontend): borrow source syntax` — seven MZ-Safe intrinsics through parser/semantic/lowering, `mir_interp.mz` memory profile + runtime ownership validation, `msf_verify` version auto-detection, `borrow_src_test.mz` |
| `42691eb` | `feat(safety): improve loop dataflow precision` — frozen corpus s35–s41, live differential 41/41, Rust normative unit tests for the shapes (mozhi-mir 72 tests), loop matrix + 50-loop convergence stress in `borrow_test.mz` |
| `d2931c5` | `feat(frontend): module imports` — `modload.mz` whole-program resolution/merge, `drv_compile_file`, import statements as documented lowering no-ops, `import_test.mz` |
| (this commit) | `docs: SHF Stage 7 completion report` + MZ_SAFE.md + README updates |

## 4. New and modified files

New: `selfhost/frontend/modload.mz`, `selfhost/frontend/{v2_test,
borrow_src_test,import_test}.mz`,
`selfhost/frontend/parity/safety/s35..s41 (7 documents)`,
`docs/SHF_STAGE7_AUDIT.md`, this report.
Modified: `selfhost/frontend/{mir,mir_check,mir_safety,driver,semantic,
mir_interp,borrow_test,safe_test,mir_test,selfhost_dogfood_test}.mz`,
`selfhost/frontend/native_inventory.mz` (regenerated: 81 files / 741
functions), `selfhost/frontend/tools/gen_inventory.py` (worktree path),
`compiler/mir/src/safety/loans.rs` (+7 normative unit tests),
`docs/MZ_SAFE.md`, `selfhost/frontend/README.md`.

## 5. The aggregate blocker — root cause and design (workstream D.2/D.3 outcome)

Audited surface across the 16 core frontend modules: builtin calls
`push` 390, `len` 244, `string` 81, `slice` 67, `ord` 39, `typeof` 37,
`char` 9, `pop` 5, `int`/`float`/`keys` (small); index reads/writes
(parser.mz 147 sites); map/array literals; namespace-qualified adapter
calls; string concatenation with `+`; string equality.

Root cause of the "one stage" framing being wrong: containers hold
mixed content (AST nodes are maps/arrays/strings/numbers), so an
element read (`value_get`) must produce a value usable in scalar
positions — string equality, concatenation, call arguments, returns.
That forces:

1. a `Type::Value` (dynamically typed) slot domain in the normative
   Rust verifier, with runtime-dispatched opcodes
   (`value_len/get/set/push/pop/has/del`, `list_new`, `map_new`);
2. string coercion rules for `+` and `string()` on Value operands;
3. Value-tolerant `eq`/`ne`/`truthy`/`print` typing;
4. the same in `mir_check`/`mir_safety`/writer/reader/`mir_interp`;
5. lowering-side kind tracking good enough to pick list vs map
   constructors and to reject genuinely ambiguous sites.

That is a coherent, bounded design — and it is the Phase 4+ backend
project MZ_SAFE.md already planned, not a stage-sized patch. Landing it
would require the normative extension, the interchange bump, the
verifier/optimizer/evaluator ports and the inference to move together;
a partial landing across six files would break the byte-parity
property between the two verifiers on any document that used it. Per
the mission's blocker protocol, the root cause is documented, the
design recorded here, and no code was landed for it.

Current honest state per module (measured with `mzc check` + a
whole-program probe): **every core module now merges its import closure
and passes semantic; every module stops at the aggregate profile**
(first diagnostics: `SHM001 method call` / `array literal` / `map
literal` / `index expression`, or `SHM008 unknown function 'len'`-class
for builtin aggregate functions). The import and unknown-cross-module-
function blocker classes are gone.

## 6. Differential test evidence (executed, not claimed)

Frozen corpus: **41 documents** (15 Phase 1 ownership + 19 Phase 2
loans + 7 stage 7 loop shapes). `expected.txt` re-captured from the
Rust oracle built on this machine, then diffed live against the Mozhi
port:

```
$ python3 selfhost/frontend/tools/run_safety_differential.py
rust oracle verdicts: 41
mozhi port verdicts:  41
OK ... (all 41 lines)
DIFFERENTIAL PASSED: Rust and Mozhi verifiers agree on every document
```

**15 accepts, 26 rejections, 100% agreement; s01–s34 verdicts are
byte-identical to stage 6.** New shapes (s35–s41): fresh loan per
iteration (accept), loop-carried loan ended after exit (accept), nested
loops with an inner re-borrow (accept), multi-exit break shape (accept),
end on one back-edge with a body use (reject, MZS005 expired), end
inside the loop + use after the loop (reject, MZS005 double end), mutable
borrow at the loop merge while the loan is used on the other path
(reject, MZS003).

## 7. Full regression results (all executed on this machine)

**19/19 suites pass, exit 0** (the 16 stage 1–6 suites + v2_test +
borrow_src_test + import_test), **5/5 dogfood parts pass**:

| Suite | Result | Notes |
|---|---|---|
| lexer/parser/semantic/mir tests | pass | frozen stage 3–4 contracts |
| parity_test | pass | frozen interchange v1 byte-identity |
| corpus_semantic/corpus_lower | pass | whole-corpus classification |
| native_parse/selfhost_parse | pass | production-parse differential, regenerated inventory (81 files / 741 functions) |
| opt_adapters/opt/opt_equiv | pass | O0≡O1≡O2≡O3 unchanged |
| driver_test | pass | driver + artifact round trips |
| safe_test | pass | 41-document frozen differential |
| selfhost_pipeline_test | pass | end-to-end source→artifact→verify→execute |
| borrow_test | pass | + s35–s41 matrix + 50-loop convergence stress (152-block CFG) |
| v2_test | pass | 38-doc round trip, 10 reader-rejection classes, driver verify path |
| borrow_src_test | pass | lowering shapes, pipeline rejections, 7 runtime trap classes, 6 SHM011 diagnostics |
| import_test | pass | closure shape, cycle safety, shadowing, external passthrough, per-module blocker class |

Rust: `cargo test --workspace --offline` — **66 suites, 122 tests,
0 failures** (`mozhi-mir`: 72 tests including the 7 new loop-shape unit
tests). Live differential: 41/41 (§6).

## 8. Performance measurements (reproducible: `scripts/stage7_perf.py`)

| Measurement | Value |
|---|---|
| Safety/loan analysis, 41-doc corpus — Rust oracle | **0.99 ms** wall (0.024 ms/doc), peak RSS 12.9 MB |
| Same corpus — Mozhi port | **28.7 ms** net of 2.3 ms startup (0.699 ms/doc), peak RSS 16.6 MB (interpreter floor 12.7 MB) |
| Port vs oracle | ~29× wall — bootstrap interpreter vs compiled Rust; parity, not speed, is the gate |
| Compiler frontend (`mzc check`, incl. startup + lowering attempt) | region 61 ms, loan 337 ms, borrow_check 489 ms, lexer 344 ms, parser 1,295 ms |
| Whole-program merge (driver.mz: 20 modules / 385 statements) | 2,606 ms net of startup |
| MIR reader over the frozen corpus | 19.1 ms net (0.466 ms/doc) |
| Runtime execution in `mir_interp` (owned program: alloc/borrow/read/move/drop) | 0.005 ms/run over 50 runs |
| Bootstrap build, source-only (`MOZHI_NATIVE=0`) | C++-only build ≈ 55 s on this machine; no rustc needed |

Correctness preceded speed everywhere; no optimizer tuning was done.

## 9. Bootstrap readiness / independence (workstream F, proven)

**Executed proof** (`scripts/stage7_bootstrap_proof.sh`): the bootstrap
interpreter built with `MOZHI_NATIVE=0` (the Makefile's source-only
configuration — no `libmozhi_compiler.a`, no rustc in the build) is
1.2 MB (vs 6.3 MB embedded-native) and runs the **complete frontend:
19/19 suites, 5/5 dogfood** — lexer → parser → semantic → lowering →
structural + safety verification (incl. all 41 frozen documents) →
optimizer → reference evaluator → driver. The embedded Rust staticlib
is the *native-build accelerator*, not the substrate the self-hosted
frontend needs.

Dependency audit (what still touches Rust, verified on the tree):

| Dependency | Status after stage 7 |
|---|---|
| Running `.mz` programs (interpreter core) | **Rust-free proven** |
| `mozhi build --mode native` (embedded JIT) | Rust-owned; degrades to an explicit compile-time refusal in source-only builds |
| MZX packaging (`mzx_module.o`) | C++ (sqlite/zlib), no Rust |
| Production `mz` scalar toolchain (`compiler/*` crates) | Rust, unchanged — normative oracle role |
| Differential oracle (`tools/safety_oracle`) | Rust, by design (normative reference) |

Staged migration next steps: (1) make the native-build refusal message
the documented behavior of source-only distributions (done at the code
level this stage); (2) port `mozhi build --mode native`'s artifact path
to the `.mz` backend (`native/*.mz`) or accept the documented gap;
(3) grow the aggregate profile (§5) so the frontend can compile itself;
(4) MZX safety sections (MZ-Safe Phase 6).

## 10. Known limitations (explicit, not silent)

1. **Aggregates do not lower** — the D.2/D.3 profile is designed and
   root-caused, not landed (§5). Every core module passes whole-program
   semantic analysis and stops at the aggregate profile; no
   `mzc build` of the frontend's own modules is claimed.
2. **No store-through-ref opcode** in the normative model — owned slots
   hold their zero-initialized value; source-level borrows observe
   zero-init values, conflicts, escapes and expiration (MZ_SAFE.md §10
   limitation 4 stands).
3. **One loan per ref slot** (stage 6 limitation stands); re-borrowing
   into the same variable is a lowering type change (fresh slots).
4. **The engine, MZX and the native backend keep rejecting
   memory-bearing and aggregate-bearing modules** (MZS010 /
   unknown-opcode gates, unchanged). Execution of the memory profile
   exists in the reference evaluator only.
5. **The Mozhi v2 reader validates presence/types/bounds explicitly**
   but not byte-order (the Rust cursor is the strict normative gate) —
   documented divergence.
6. **Field-order strictness of the writer follows the Rust writer
   exactly for the opcodes it knows; anything else is refused**, so a
   future aggregate profile must extend both writers in lockstep.

## 11. Remaining Stage 8 work

1. The aggregate Value profile (§5) — the prerequisite for compiling
   the frontend with itself; land normative Rust + interchange v3 + all
   .mz ports + lowering inference in one coordinated change.
2. Rust-engine owned runtime (Phase 3): heap model for the JIT.
3. Declared region scopes and outlives constraints (Phase 3+).
4. Cross-function loans behind reference-typed call signatures.
5. MZX safety sections and the backend rollout (MZ-Safe Phase 6).
6. `mozhi build --mode native` artifact path from `.mz` or the
   documented gap accepted.

## 12. Reproducible commands

```sh
# full suite sweep (19 suites + dogfood)
cd selfhost/frontend && for s in lexer_test parser_test semantic_test mir_test \
  parity_test corpus_semantic_test corpus_lower_test native_parse_test \
  selfhost_parse_test opt_adapters_test opt_test opt_equiv_test driver_test \
  safe_test selfhost_pipeline_test borrow_test v2_test borrow_src_test import_test; do \
  ../../interpreter/build/mozhi $s.mz || echo "FAIL $s"; done
for p in lexparse semir t1 t2 s5; do ../../interpreter/build/mozhi selfhost_dogfood_test.mz $p; done

# live differential (needs cargo)
python3 selfhost/frontend/tools/run_safety_differential.py

# rust workspace
cargo test --workspace --offline

# bootstrap independence proof
bash scripts/stage7_bootstrap_proof.sh

# performance measurements
python3 scripts/stage7_perf.py
```
