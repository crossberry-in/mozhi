# Stage 5 — Test Report

Branch: `tera/3.20.0-tera-driver`. Runner for the .mz suites: the
bootstrap interpreter (`interpreter/build/mozhi`, 3.20.0-tera). Every
result below is from a run in this environment; nothing is projected.

## 1. Existing test suites — all pass (before/after unchanged behavior)

Run: `cd selfhost/frontend && ../../interpreter/build/mozhi <suite>.mz`

| Suite | Result | Notes |
|---|---|---|
| lexer_test.mz | PASS | |
| parser_test.mz | PASS | |
| semantic_test.mz | PASS | |
| mir_test.mz | PASS | |
| opt_test.mz | PASS | |
| opt_equiv_test.mz | PASS | was FAILING before this stage (pre-existing `opt_unroll.mz` bug — fixed at `4a03db9`, regression test = the suite itself) |
| import_test.mz | PASS | |
| driver_test.mz | PASS | |
| parity_test.mz | PASS | interchange byte-parity with the frozen production oracle (8 programs) |
| safe_test.mz | PASS | |
| borrow_test.mz | PASS | |
| v2_test.mz | PASS | |
| selfhost_parse_test.mz | PASS | |
| selfhost_pipeline_test.mz | PASS | 7 programs × 6 checks |
| opt_adapters_test.mz | PASS | |

Backend: `native/main.mz selftest` — 6/6 checks (run from `native/`).

## 2. New suites introduced by this stage

| Suite | Result | Coverage |
|---|---|---|
| selfhost/frontend/diff_test.mz | PASS (all assertions) | byte primitives (CRC-32 known answers, SHA-256 vectors, i64 two's-complement edges), container byte-identity vs 8 frozen production containers, 18-position single-byte corruption sweep (all refused), manifest name validation, shape probe, payload round trip (structure + float bits), driver-format integration (build→verify→inspect), run output vs frozen interpreter ground truth (6 programs), error propagation |
| selfhost/frontend/bootstrap_test.mz | PASS (all assertions) | two-stage bootstrap round trip + determinism + the machine-checked self-compilation boundary (see STAGE5_BOOTSTRAP_REPORT.md) |
| tests/stage5_driver_cli.sh | 15/15 passed, 0 failed, 0 skipped | real-CLI end-to-end: exit-code contract (0/1/2), interchange build+verify, container build byte-identity, verify/inspect, tamper refusal, run agreement with the substrate, native executable build + output agreement |
| bench/stage5_driver_bench.py | run (artifact committed) | 31-rep median performance comparison, output-validated (see STAGE5_PERFORMANCE.md) |

## 3. Test counts

- Passed: 15 existing .mz suites + 3 new suites + backend selftest
  (6 checks) + 15 CLI shell checks.
- Failed: 0.
- Skipped: 0 (the shell suite's cc-dependent section ran; cc is present).
- Blocked: full driver-on-driver compilation (profile boundary —
  documented, machine-checked by `bootstrap_test.mz`, not hidden).
- Not implemented: MZXL library-container reader (different container
  family, out of this stage's program-container scope — documented).

## 4. Regression discipline

Every bug found in this stage has a test that fails without its fix:

| Bug | Found by | Regression coverage |
|---|---|---|
| `opt_unroll.mz` bare `olp_module` call broke the frontend O3 chain under `selfhost/frontend` (NAME001) | full-battery baseline run | `opt_equiv_test.mz` (O1/O2/O3 equivalence + frozen ground truth) — was failing, now passes; the fix moved the cleanup to the two call sites that hold `olp_module` in scope |
| missing fs byte-I/O (substrate gap) | audit §4.1 experiment | `diff_test.mz` byte-primitive + container layers (NUL bytes round-trip through `fs.read_bytes`) |
| i64-min literal un-lexable; `char()` limited to 0..127 | encoder work | `diff_test.mz` i64 min/max/-1/-5 round trips; `bf_hex_digit` via `slice` |
| CRC-32 final inversion missing | known-answer vector | `diff_test.mz` CRC-32 vectors ("123456789" → 0xCBF43926) |
| `print` opcode carries no dst field (decoder desync) | oracle byte-diff | `diff_test.mz` payload round trip over all 8 programs (print-heavy corpus) |
| `env()` returns null for unset variables | native-build step trace | `tests/stage5_driver_cli.sh` native section |

## 5. How to run everything

```sh
# .mz suites
cd selfhost/frontend
../../interpreter/build/mozhi diff_test.mz
../../interpreter/build/mozhi bootstrap_test.mz
# (plus the 15 pre-existing suites)

# backend selftest
cd ../../native && ../interpreter/build/mozhi main.mz selftest

# CLI end-to-end
cd .. && tests/stage5_driver_cli.sh

# performance (31 reps, median, output-validated)
python3 bench/stage5_driver_bench.py <baseline-repo> <experimental-repo>
```
