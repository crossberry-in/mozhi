# SHF Stage 5 — Self-Hosting Advancement: Completion Report

Status: **complete**. Branch `feat/selfhost-mz-frontend`, nine commits
`90a6855..96a3aa9` on top of the stage 4 tip (`6fc05f1`), pushed to origin.
Nothing merged to `main`; no release; all existing commits, branches and
frozen oracles preserved.

- Base verified before implementation: `6fc05f1` (stage 4 tip), remote
  unchanged (ls-remote compared twice), worktree
  `/home/z/my-project/worktrees/shf-s5`, bootstrap interpreter rebuilt from
  this tree.
- Baseline established first: **13/13 stage 1–4 suites pass, exit 0** on this
  machine before any change (lexer, parser, semantic, mir, parity,
  corpus_semantic, corpus_lower, native_parse, selfhost_parse, dogfood×4).

## 1. Audit findings (docs/SHF_STAGE5_AUDIT.md, commit `90a6855`)

Every claim was verified on the tree, not taken from prior reports:

1. The backend optimizer (`native/opt_*.mz`, 499 lines) already implements
   fold / strength-reduce / DCE / CFG at levels O0–O3 with verify-and-
   rollback. **Copy propagation is the one mission pass it lacks.**
2. MZ-Safe Phase 1 (whole-local ownership, MZS codes) existed **only in
   Rust** (`compiler/mir/src/safety/ownership.rs`); the Mozhi side rejected
   memory-bearing MIR by construction — the recorded docs/MZ_SAFE.md §6 gap.
3. No compiler driver existed; the production CLI contract was extracted
   from `compiler/main/src/main.rs` (check/build/export/verify, `-O0/-O1`,
   `.mir.json` default output, CLI003 misuse errors).
4. Runtime facts probed, not assumed: plain imports resolve against the
   process CWD; file-path imports against the importing script's directory;
   `argv` via `args()`; `json`/`fs` are importable built-ins; arrays copy on
   read so chain-assignment into shared elements corrupts inputs (this
   probed fact shaped every pass's functional style); `assert_eq` compares
   arrays by reference; the substrate divides integers integrally; `typeof`
   reports `boolean`; `string()` truncates integers ≥ 2^31 while `echo` does
   not; interpreter error positions misattribute inside imported modules.

## 2. Implemented features

| Phase | Deliverable | Where |
|---|---|---|
| A — driver | Full pipeline entry point + CLI behind the mz contract | `selfhost/frontend/driver.mz`, `mzc.mz` |
| B — optimizer | Copy propagation (new pass) + frontend dispatcher reusing the backend passes | `opt_copy_prop.mz`, `opt.mz` (+ adapter shims `mir_model.mz`, `util.mz`) |
| B — equivalence | Reference scalar-MIR evaluator + O0≡O1≡O2≡O3 proof | `mir_interp.mz`, `opt_equiv_test.mz` |
| C — MZ-Safe | Phase 1 ownership verifier ported to `.mz`, v2 documents verified, drop elaboration, Rust differential | `mir_safety.mz`, `safe_test.mz`, `tools/safety_oracle/`, `tools/run_safety_differential.py`, `parity/safety/` |
| D — self-hosting | End-to-end file→artifact→verify→execute regression; dogfood + corpus coverage for the new modules | `selfhost_pipeline_test.mz`, dogfood part `s5`, extended `corpus_semantic_test.mz`, regenerated `native_inventory.mz` |

Design constraints honored (audit §4): the backend optimization algorithms
stay single-sourced in `native/` (loaded through adapter shims, no
reimplementation); `native/*.mz` production sources were **not** restructured
(only one surgical bug fix in `native/opt_dead_code.mz`, below); no new
dependencies.

## 3. Changed files (43 files, +3,724/−23)

New `.mz` modules: `mir_model.mz`, `util.mz`, `opt_copy_prop.mz`, `opt.mz`,
`mir_interp.mz`, `mir_safety.mz`, `driver.mz`, `mzc.mz`,
`safety_corpus_run.mz`.
New tests: `opt_adapters_test.mz`, `opt_test.mz`, `opt_equiv_test.mz`,
`driver_test.mz`, `safe_test.mz`, `selfhost_pipeline_test.mz`.
New artifacts: `parity/safety/` (15 frozen v2 documents + `expected.txt`
frozen from the Rust oracle), `tools/safety_oracle/` (zero-dependency cargo
oracle), `tools/run_safety_differential.py`.
Modified: `native/opt_dead_code.mz` (bug fix), `mir.mz` (one-line bug fix),
`selfhost_dogfood_test.mz`, `corpus_semantic_test.mz`, `native_inventory.mz`
(regenerated), `tools/gen_inventory.py` (stale path), `README.md`,
`docs/SHF_STAGE5_AUDIT.md`.

Two real bugs the new tests caught and fixed:

1. **`native/opt_dead_code.mz`**: terminator reads were collected inside the
   per-instruction loop, so a value whose only uses were empty blocks'
   return/branch terminators was deleted as dead (unsound). The
   dispatcher's verify-then-rollback would have caught the broken output,
   but the pass itself was wrong. Backend selftest after the fix: 6/6.
2. **`mir.mz ml_f64_bits`**: the normalization loop used the substrate's
   integer division for int inputs (`10000000000` produced the bits of
   2^33). Float literals were unaffected — which is why the frozen
   interchange parity still passed. Found by the evaluator round-trip test.

## 4. Test results (all executed on this machine; final sweep)

**20/20 suites pass, exit 0** (each command run; every `exit=0` observed):

| Command | Exit | Notes |
|---|---|---|
| `mozhi lexer_test.mz` | 0 | 145 assertions (stages 1–3, unchanged) |
| `mozhi parser_test.mz` | 0 | 333 assertions (stages 3–4, unchanged) |
| `mozhi semantic_test.mz` | 0 | 116 assertions (stage 4, unchanged) |
| `mozhi mir_test.mz` | 0 | 143 assertions (stage 4 + the ml_f64_bits fix) |
| `mozhi parity_test.mz` | 0 | frozen interchange parity, byte-identical |
| `mozhi corpus_semantic_test.mz` | 0 | 39 corpus files + **14 selfhost files** zero semantic errors |
| `mozhi corpus_lower_test.mz` | 0 | 27 native files, structured SHM classification |
| `mozhi native_parse_test.mz` | 0 | production-parse differential (regenerated inventory) |
| `mozhi selfhost_parse_test.mz` | 0 | std/* differential |
| `mozhi opt_adapters_test.mz` | 0 | 28 assertions: adapter shims + 4 backend passes |
| `mozhi opt_test.mz` | 0 | 45 assertions: copy-prop rules + dispatcher levels |
| `mozhi opt_equiv_test.mz` | 0 | O0≡O1≡O2≡O3 on all 8 lowerable parity programs |
| `mozhi driver_test.mz` | 0 | 30 assertions: stage matrix, artifact identity, DRV codes |
| `mozhi safe_test.mz` | 0 | 15-document frozen differential + matrix + elaboration |
| `mozhi selfhost_pipeline_test.mz` | 0 | 7 programs × 6 end-to-end checks |
| dogfood `lexparse` / `semir` / `t1` / `t2` / `s5` | 0 | self-parse + self-analyze + SHM001 classification |

CLI transcript (real invocations, exit codes observed):

```
mzc.mz check  parity/p01_arith.mz      -> "checked (self-hosted scalar profile)"  exit 0
mzc.mz build  parity/p01_arith.mz -O2  -> "built /tmp/s5_p01.mir.json (interchange v1, 999 bytes)"  exit 0
mzc.mz export parity/p10_multi.mz      -> "exported ... (interchange v1)"  exit 0
mzc.mz verify /tmp/s5_p01.mir.json     -> "verified: interchange v1"  exit 0
mzc.mz verify /tmp/s5_bad.json         -> "error[DRV001] ...: interchange text is not valid JSON"  exit 1
mzc.mz check  /tmp/nope.mz             -> "error[CLI001] ..."  exit 1
mzc.mz frobnicate                      -> usage + "CLI003: unknown command"  exit 2
mzc.mz build parity/p09_neg.mz -O9     -> "CLI003: unknown optimization level 'O9'"  exit 2
```

MZ-Safe differential (tools/run_safety_differential.py, executed):

```
DIFFERENTIAL PASSED: Rust and Mozhi verifiers agree on every document
(15/15 verdicts, message-identical: 2 accepts, 13 rejections —
MZS001/002/005/008 + MIR001/MIR002 texts byte-identical to the oracle)
```

## 5. Performance (bootstrap interpreter, this sandbox)

| Measurement | Value |
|---|---|
| Driver `check` per parity program (10 programs) | 14.8–44.8 ms, avg **26.0 ms** (≈15 ms interpreter startup) |
| Driver `build -O2` wall time | 21.9–61.2 ms |
| Driver `build -O2` peak RSS | 14.8–18.4 MB |
| Artifact size O0 → O2 | 11.2–25.5% smaller (e.g. p01: 1280 → 999 B) |
| Reference evaluator throughput | **73,600 steps/s** (20k-iteration loop, correct result 199,990,000) |
| All 20 suite runs, grand total | **26.9 s** |
| Stage 4 suites, unchanged behavior | semantic_test 0.11 s, mir_test 0.27 s, parity_test 0.17 s, corpus_lower 2.82 s (stage 4: 2.95 s — no regression); corpus_semantic 4.62 s (was 0.6 s — grew by design: 14 selfhost files analyzed, was 4) |

No performance regression was observed on any stage 1–4 suite.

## 6. Remaining limitations (explicit, not silent)

1. **Substrate**: the C++ interpreter still executes everything; the Rust
   scalar toolchain remains the frozen-oracle exporter. Stage 5 completed
   the first Mozhi-implemented pipeline (compile→verify→optimize→execute)
   but did not reduce the bootstrap dependency itself.
2. **Scalar profile only**: arrays, maps, imports, match, fn literals,
   null, defaults/rest in lowered code remain SHM001 — same as the
   production scalar frontend. Extending the interchange is a backend
   project.
3. **Driver diagnostics**: lex/parse/semantic carry real line:col; the
   lowering stage reports `[code, message]` and the driver normalizes to
   line 0 (frontend gap, documented; fix = thread node positions through
   mir.mz's ~30 error sites).
4. **MZ-Safe boundary**: Phase 1 only — loans/regions (Phase 2), GC
   (Phase 4), unsafe/FFI (Phase 5) are not modeled; Owned values cannot be
   parameters/arguments/returns (normative Phase 1 constraint). No
   Rust-equivalent guarantee is claimed; the guarantee is exactly the
   differential: Mozhi agrees with the Rust verifier on the frozen corpus.
5. **Evaluator**: int_str constants above 2^53 accumulate in f64 (ulps-level
   divergence possible); `string()` rendering of int values ≥ 2^31 differs
   from `echo` (substrate quirk, documented); the scalar corpus stays
   inside the exact range.
6. **Frozen inventory**: regenerated to cover the stage 5 files; future
   files need a re-run of `tools/gen_inventory.py` (needs the rebuilt
   `prod_dump` oracle binary).

## 7. Commit hashes (9, in order)

| Commit | Content |
|---|---|
| `90a6855` | docs: SHF stage 5 audit |
| `b579577` | feat: adapter shims reuse the backend optimizer passes |
| `6a9b9f1` | feat: copy propagation + frontend optimizer dispatcher (+ opt_dead_code.mz bug fix) |
| `bb75dd7` | feat: reference MIR evaluator + optimizer equivalence proof (+ ml_f64_bits fix) |
| `fa4a04d` | feat: compiler driver + self-hosted CLI behind the mz contract |
| `77d6730` | fix: driver verify results carry the warnings field |
| `e39ed2d` | feat: MZ-Safe Phase 1 ownership verifier in Mozhi + Rust differential |
| `0c086cc` | test: self-hosting pipeline + dogfood coverage + inventory regeneration |
| `96a3aa9` | docs: frontend README stage 5 |

Pushed: `6fc05f1..96a3aa9 → origin/feat/selfhost-mz-frontend` (fast-forward;
`main` untouched; no force-push; no release).

## 8. Next-stage recommendations

1. **MZ-Safe Phase 2 (loans/regions, NLL)** — both verifier sides now exist;
   extend the differential corpus and port loans to `mir_safety.mz`.
2. **Bootstrap (self-hosting roadmap Phase 4)** — compile `driver.mz`'s own
   pipeline with itself; the evaluator is the seed execution engine for
   owned MIR; the driver CLI is the seed `mz` replacement surface.
3. **Interchange v2 emission** — teach `mir.mz` to write v2 documents once
   the language grows Owned/Move/Drop source syntax; the verifier side is
   ready.
4. **Lowering diagnostics** — thread source positions through mir.mz's
   error sites so driver SHM diagnostics carry line:col.
5. **Copy-prop across iterations** — the function-wide rule converges via
   the O3 fixpoint; a dominator-tree version would converge in one pass
   (performance, not correctness).
