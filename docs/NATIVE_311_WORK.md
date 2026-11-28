# Mozhi 3.11.0 implementation checklist

Target version: **3.11.0**, unpublished work, not a declaration of release readiness.
Audit checkpoint: 2026-11-27, branch arena/5489fe5b-mozhi, HEAD e3ba950.
No new push, tag or GitHub release is authorized by this implementation request.

## Audit before editing

- [x] Inspect Git status: 14 pre-existing modified documentation files and 12
  historical untracked benchmark files; preserve all of them.
- [x] Read native frontend, typed scalar MIR, MZX, stack-slot emitters, runtime,
  CLI, package stager and integration tests; retain independent format 1.0/ABI 1.
- [x] Compare established C parser's else-if syntax with native parser rejection.
- [x] Measure current release LCG baseline before optimization; raw output in
  ignored interpreter/build/native311/phase2/before.json (to retain with after).
- [x] Query registry for @crossberryweb/mozhi, mozhi-linux-x64-gnu and
  mozhi-linux-arm64-gnu at exactly 3.11.0: HTTP 404 for all three. This is an
  availability check, not proof of account ownership or future immutability.
- [x] Existing npm/package.json is the historical 3.10 Node launcher; do not
  relabel its old C binary as the new Rust implementation. Stage a separate
  3.11.0 native candidate; public replacement remains gated by compatibility.

## Implementation and validation work

- [x] Align active native crate/binary/package candidate versions to 3.11.0.
- [x] Support bounded else-if chains with existing syntax, without changing MIR.
- [x] Add useful offline native help with packaged docs, runnable examples,
  expected output and explicit unsupported feature topics.
- [x] Add documentation-example and installed help/MZX/build tests.
- [x] Reduce measured x64 numeric helper overhead with checked native integer
  arithmetic/comparisons; preserve float/overflow/error helper paths and aliases.
- [x] Execute O0/O1 differential, edge-case and sanitizer regression tests.
- [x] Compare before/after equivalent workload with raw results, median/p95.
- [x] Test actual native tarball outside checkout with empty PATH.
- [x] Review final Git diff and report exact results and blockers.

## Known release gates (not bypassed by exact version output)

- Full language/stdlib/modules/collections/closure/object/async compatibility is
  missing in the Rust scalar path. Existing 3.10 remains a separate legacy path,
  not a hidden runtime fallback. SSA/register allocation/AOT are not implemented.
- Native x64 works locally. ARM emitter exists but actual ARM execution is not
  yet evidenced; new optimizations must not be called ARM-validated.
- Prior TSan concurrency run exited 66 with three warnings. Needs instrumented
  std investigation. ASan cannot instrument hand-emitted instructions.
- Complete SBOM/license/security audit, signing/provenance and RC gates are open.
- Publish only if all required tests pass AND authenticated ownership is verified
  without exposing credentials AND registry 3.11.0 is still absent. Otherwise do
  not publish or choose a different version. Never print npm configuration/token.

C-style for loops were also implemented after auditing the C parser/evaluator.
The explicit native condition must be Bool or omitted; for-in/ranges remain
unsupported. Initializer scope, continue-to-increment and break behavior have
executed positive/negative/edge/differential tests and local help examples.

See [current validation and publication blockers](NATIVE_311_CURRENT_REPORT.md).
The checked items above are this incremental slice, NOT the full mission or a
complete test campaign. Publication remains blocked by the release gates below.
