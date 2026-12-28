# v3.20.0-tera — Phase Status (master prompt §11)

Status: honest per-phase ledger for the tera release. **Completed** items
are implemented AND verified in this tree; **planned/blocked** items are
not claimed as done. The release itself is an experimental prerelease
(`v3.20.0-tera`, tagged from the tera feature branch) — per §14 no stable
release is created while acceptance criteria remain open, and the pinned
`v3.20.0` stays the compatibility baseline.

| Phase | Scope | Status | Evidence / acceptance criteria |
|---|---|---|---|
| 0 — source audit | full repo audit | **completed** | `docs/tera/PHASE0_AUDIT.md` (inventory + component map + risks) |
| 1 — non-.mz dependency inventory | Rust/C/C++/Go/JS mapping | **completed** | audit §2/§4 (443 .mz files; substrate blocks identified) |
| 2 — component map | every component → its .mz counterpart | **completed** | audit §3 (stage-3/4 frontend complete; driver/runtime gaps named) |
| 3 — pure .mz frontend | lexer, parser, semantic, MIR | **completed previously (stages 3–4)**, re-verified | `selfhost/frontend/*` — differential-tested against the production parser (see `docs/SELFHOST_STAGE3/4.md`); no regressions in this branch's suites |
| 4 — pure .mz compiler + optimizer | driver + optimizer chain | **partially complete — blocked on .mz driver** | optimizer + codegen are .mz (`native/`); the dispatching driver is still C++ `main.cpp` (audit §3); stage-5 driver is the next milestone |
| 5 — pure .mz backend | native targets | **completed previously**, re-verified | `native/target_{x86_64,arm64,riscv64}.mz`, regalloc, peephole; evolution + differential suites pass on this branch |
| 6 — runtime / interpreter / linker in .mz | largest remaining block | **planned — not started** | honest gap: the .mz sources run on the C+++Rust bootstrap substrate; no .mz runtime exists yet (audit §4) |
| 7 — MZX build + verify system | container build/verify | **completed** | `mz pkg build --format mzx`, container integrity, ABI 1/2, platform stamps; `tests/mzx_module_test.sh` 80/80 on this branch; pipeline checks V05–V07/V13/V16 exercise it per package |
| 8 — multi-repo package support | packages in separate repos | **completed (install side) + tera verification side** | `mz i github:user/repo[@tag|#ref]` (existing, suites green: pkg 78, pkg_fast 58, manager 32, resolve 23, import_mzx 3); §5 external scaffold via `mz pkg create --layout external`; manifest migration `mzpkg.toml` |
| 9 — automatic package build + testing | 16-check pipeline | **completed** | `mz pkg verify --full` (V01–V16 + VRG), reports at `build/verify-report.{json,md}`, mandatory failures block; `tests/pkg_publish_test.py` 52/52; manual end-to-end runs on a source package (10 pass) and an MZX package (14 pass) |
| 10 — MZLib publishing | registry integration | **completed (client) — registry publish API missing (documented)** | `mz search` live against mzlib.vercel.app; `mz pkg publish` full flow; missing publish endpoint probed + documented in `docs/tera/MZLIB_API_NOTES.md`; backward-compatible extension: registry-entry bundle + GitHub release + staged exit 2 (never faked success) |
| 11 — bootstrap / self-hosting verification | compiler compiles itself | **blocked (depends on phases 4+6)** | §12 checks (two-stage compare, substrate-free runtime) cannot pass until the .mz driver+runtime exist; not claimed |
| 12 — performance + compatibility | benchmarks vs pinned baseline | **completed (this release's scope)** | `bench/perf_suite.py` 31 reps/3 warmup/median vs rebuilt `v3.20.0` baseline — results in `docs/tera/BENCHMARKS_TERA.md`; all suite timings within noise (structure work adds no runtime overhead) |
| 13 — final release | 3.20.0-tera | **completed as prerelease** | tag `v3.20.0-tera` on the tera branch; GitHub prerelease with linux-x86_64 binary + SHA256SUMS + phase docs; stable `v3.20.0` untouched (assets + latest flag) |

## Final acceptance criteria (§15) — honest scorecard

- [x] MZX builder and verifier work correctly (V05–V07/V16 + 80-check ABI suite)
- [x] External repositories can build independent MZX packages (single-command builds, per-platform artifacts)
- [x] Rust/C/C++ implementations accessible through supported package APIs (MZX ABI v1/v2, `mzx_abi.h` contract unchanged)
- [x] Package versions + ABI compatibility enforced (`[package] mozhi` pin, `[mzx] abi`, container checks)
- [x] Package tests run automatically (V09/V10 re-exec pipeline)
- [x] Failed packages cannot be published (mandatory-failure block, tested)
- [ ] Mozhi compiler/backend/runtime/package manager implemented in .mz — **source-level .mz exists for frontend/backend/optimizer; runtime + driver + package manager are still bootstrap substrate** (phases 4/6)
- [ ] MZLib publishing works automatically end-to-end — **client complete; blocked by the registry's missing publish API (documented), publish reports "staged" honestly**
- [ ] Full self-hosting bootstrap passes — **blocked (phase 11)**
- [x] Existing compatibility tests pass (all pkg/mzx/import suites green on this branch)
- [x] Performance reports generated
- [x] Release artifacts reproducible + verified (checksums, container re-verification, end-to-end download check)

## Verification runs recorded for this release

1. Interpreter build: clean (`make -j2`, Rust embedded, OpenSSL on).
2. Suites: pkg_manager 32 OK · pkg_resolve 23 OK · pkg_test.sh 78/0 ·
   pkg_fast_test.sh 58/0 · mzx_module_test.sh 80/0 · import_mzx 3/0 ·
   npm_package OK · native311_package OK (6 toolchain skips) ·
   pkg_publish_test.py 52/0.
3. Live registry: health + search + idempotency block exercised against
   `https://mzlib.vercel.app`.
4. Hermetic registry: 52-check mock-registry suite.
