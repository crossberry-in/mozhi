# Mozhi Initial Audit

Date: 2026-12-23
Working branch: `feat/selfhost-mz-stage8` (created from `feat/selfhost-mz-stage7` @ `33ac843`)
Scope: repository state, remote state, releases, bootstrap compiler, baseline tests, source policy, external ecosystem.

## 1. Repository identity

- Remote: `https://github.com/crossberry-in/mozhi.git` (origin).
- Account: `crossberry-in` is a **user** account, not an organization (org API returns 404).
- Default branch on remote: `main` = `f1674e6f1e41aa76fd76038c0e558f81476a2ad1` (verified via `git ls-remote`).

## 2. Local clone state (findings)

- The sandbox clone was **stale**: it had been cloned when `origin/main` was at `cef00c8`
  ("mzpm-api: classify backend outages/quota exhaustion as 503 backend_unavailable").
- Local-only commit on `main`: `10ce3ef` — "3.13.0 release: public distribution pipeline,
  version unification, graphics spec" (authored 2026-12-06, never pushed). **Superseded**:
  the remote already has tags `v3.13.0` (→ `5496ede`), `v3.15.0` and `v3.15.1`.
  Preserved untouched on local `main`; not force-pushed, not deleted.
- Shallow clone: `git rev-parse --is-shallow-repository` = `true` (grafted history, depth 1–2).
- File-mode noise: 480 files reported "modified" with **0 insertions / 0 deletions** —
  sandbox chmod artifact. Resolved with `git config core.filemode false` (no content lost).
- Stash: empty. Index: empty. No unknown content changes existed.
- `feat/selfhost-mz-stage7`, `feat/selfhost-mz-stage6`, `feat/selfhost-mz-frontend`,
  `feat/selfhost-phase1-audit`, `feat/mz-safe-hybrid-roadmap` exist on the remote.

## 3. Actions taken this audit

1. `git fetch --depth=1 origin feat/selfhost-mz-stage7 main` — both `33ac843` and `f1674e6`
   now present locally; `origin/main` refreshed to `f1674e6`.
2. Created branch `feat/selfhost-mz-stage8` from `33ac843f04572a82601288db0c2f7586fb4d95ab`
   and checked it out (working tree clean; local `main` left untouched as backup of `10ce3ef`).
3. Rebuilt the interpreter from source (see §5).

## 4. Releases and tags observed on remote

`v2.7.0`, `v-libs-1.0.4`, `v-libs-1.0.5`, `v-libs-latest`, `v3.13.0`, `v3.15.0`, `v3.15.1`.
Latest release line is therefore **v3.15.x**; the remote `main` head is still `f1674e6`.

## 5. Bootstrap compiler

- Source: `interpreter/` (C++17 core + embedded Rust staticlib `mozhi-fast/src/embedded.rs`,
  built via `make` with `rustc` on PATH).
- Built binary: `interpreter/build/mozhi`, reports **Mozhi v3.18.0**.
- SHA-256 (local build artifact, informational):
  `ac2497e54f05d891e21b9c48a4ac1d7aa6c18eea7abfd171685b2f69140b4270`.

## 6. Baseline test results (reproduced 2026-12-23 on branch `feat/selfhost-mz-stage8`)

Frontend suites (`selfhost/frontend/*.mz` run by the built interpreter):

```
PASS lexer_test.mz  PASS parser_test.mz   PASS semantic_test.mz  PASS mir_test.mz
PASS parity_test.mz PASS corpus_semantic_test.mz  PASS corpus_lower_test.mz
PASS native_parse_test.mz  PASS selfhost_parse_test.mz  PASS opt_adapters_test.mz
PASS opt_test.mz    PASS opt_equiv_test.mz  PASS driver_test.mz    PASS safe_test.mz
PASS selfhost_pipeline_test.mz  PASS borrow_test.mz
--- suites: 16 pass, 0 fail
PASS dogfood lexparse  semir  t1  t2  s5  --- dogfood: 5/5 pass
PASS import_test.mz  PASS borrow_src_test.mz  PASS v2_test.mz  PASS safety_corpus_run.mz
```

Totals: **20/20 frontend suites PASS, 5/5 dogfood PASS.**

Rust workspace tests: `cargo test --workspace` → **122 passed, 0 failed**
(11+7+8+4+5+72+11+4 across crates).

Frozen differential corpus `selfhost/frontend/parity/safety/`: **41 `.mir.json` documents**
(s01–s41) + 2 index files. Runner `tools/run_safety_differential.py`:
`DIFFERENTIAL PASSED: Rust and Mozhi verifiers agree on every document`.

## 7. Source policy audit (external languages in Core)

Per the Pure-MZ core policy, the following **legacy exceptions** exist in the repo and are
recorded here rather than silently removed (migration in progress via the self-host stages):

- `compiler/` — Rust workspace (lexer/parser/semantic/mir/mzx/backends/frontend/main).
- `interpreter/` — C++17 runtime + vendored SHA reference code (`interpreter/vendor/sha-rfc6234`).
- `mozhi-fast/` — Rust compiler library embedded into the interpreter.
- `installer/`, `cmd/mozhi-tui/` — Go.
- `site/`, `language-server/` — TypeScript / Node.
- `pkgs/lexer/native/`, `bindings/` — Rust/C/C++/Python/JS samples and native package sources.

No new foreign-language implementation was added by this audit. Pure-MZ self-host frontend
(16 modules) lives in `selfhost/frontend/` and passes the full pipeline (§6).

## 8. External ecosystem

- `https://mzlib.vercel.app` — reachable (HTTP 200). Registry API audit still pending.
- Existing `crossberry-in` package-like repos found (reuse before creating new ones):
  `mozhi-crawler`, `mozhi-datetime`, `mozhi-examples`, `mozhi-json`, `mozhi-list`,
  `mozhi-math`, `mozhi-pkg`, `mozhi-stdlib`, `mozhi-string`, `mozhi-strings`,
  `mozhi-test`, `mz-lib`, `mz-math`, `mz_shell`, `mznn`.

## 9. Blockers / pending items

1. **Push pending**: no PAT is present in this session (no `MOZHI_TOKEN`, no token file,
   no git credential helper). Commit is local until the token is provided.
2. MZLib registry schema/API deep audit not yet done (site reachable; API routes need review).
3. Full benchmark suite re-run on this hardware not yet done (prior results exist under
   `benchmarks/results/` from earlier hardware/CI runs; treat as historical).

## 10. Next steps (Stage 8, PHASE 1+)

1. Architecture audit of the MIR value domain (scalar-only limitation) → `docs/SHF_STAGE8_AUDIT.md`.
2. Value contract document, Rust normative implementation, MIR v2 interchange, Pure-Mozhi
   port, aggregate lowering, MZ-Safe ownership, frontend/backend integration, differential
   tests (s42+), performance baseline vs Stage 7.
3. All work on `feat/selfhost-mz-stage8`; `main` and the frozen s01–s41 corpus remain untouched.
