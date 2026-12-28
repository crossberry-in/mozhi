# Stage 5 — Source Audit (Pure Mozhi Compiler Driver & Self-Hosting Foundation)

Status: audit performed on branch `tera/3.20.0-tera-driver` (base
`tera/3.20.0-tera-foundation` = `60341a3`), before any Stage-5
implementation change. Every API named below was inspected in its
implementation, not assumed. Companion documents:
`docs/tera/PHASE_STATUS.md` (release-level ledger),
`docs/tera/PHASE0_AUDIT.md` (repo-level inventory).

## 1. Mission fit — what already exists

The tera branch already carries an SHF (self-hosting frontend) line whose
stage numbering overlaps this mission's. Concretely, a compiler driver in
.mz **exists** (`selfhost/frontend/driver.mz`, committed at `fa4a04d`)
behind a CLI (`selfhost/frontend/mzc.mz`) with verbs `check | build |
export | verify` producing **interchange v1 JSON documents**. What this
stage adds is the missing half of the mission §4 pipeline: backend
selection, executable/MZX output generation, the `run` verb, `.mzx`
inspection/verification, differential testing against the bootstrap
toolchain, and the two-stage bootstrap verification.

## 2. Component inventory (inspected)

### 2.1 Pure .mz compiler components — `selfhost/frontend/` (runs on the C++ interpreter)

| Module | Lines | Role | Public API (verified) |
|---|---|---|---|
| `lexer.mz` | 411 | scalar-profile lexer | `lx_lex(src) -> [tokens, errors]` |
| `parser.mz` | 1513 | Pratt parser, production-faithful | `pa_parse(tokens) -> [program, errors]` |
| `semantic.mz` | 953 | scope/type checking | `se_check(prog) -> {ok, errors, warnings}` |
| `mir.mz` | 2099 | MIR lowering + interchange v1 writer | `ml_lower(prog, sem)`, `ml_to_interchange(module)` |
| `mir_check.mz` | — | MIR structural verifier | `mc_module(doc) -> {ok, errors}` |
| `mir_safety.mz` | — | MZ-Safe (v2) memory verifier | `msf_verify(doc)` |
| `mir_interp.mz` | — | reference MIR evaluator | `msi_run(prog, opts) -> {ok, errors, output, ret, steps, truncated}` |
| `opt.mz` | 148 | frontend optimizer dispatcher O0–O3 | `oft_run(prog, level, report)` |
| `opt_copy_prop.mz` | — | copy propagation (new in stage 5 line) | `ocp_module(prog)` |
| `modload.mz` | 181 | import graph resolution + whole-program merge | `mo_merge_program(path) -> {ok, errors, program, modules, nmerged, nshadowed}` |
| `driver.mz` | 280 | pipeline driver | `drv_compile_source`, `drv_compile_file`, `drv_build_file`, `drv_verify_text`, `drv_format_diag`, `drv_render` |
| `mzc.mz` | 150 | self-hosted CLI | `mzc_run(argv) -> {code, out}` |
| `native_inventory.mz` | 93 | frozen production-parse ground truth | data |
| `parity/`, tests | — | 10-program differential corpus + suites | see §7 |

### 2.2 Pure .mz backend — `native/` (runs on the same interpreter)

| Module | Role | Public API (verified) |
|---|---|---|
| `pipeline.mz` | orchestration: interchange → verify → optimize → select → peephole → regalloc → emit | `pipe_build(text, target, opt, out_path, dump_asm)` |
| `target_x86_64.mz` / `target_arm64.mz` / `target_riscv64.mz` | instruction selection per target | `t86_/t64_/trv_emit_function(fi, f, opt)` |
| `reg_allocator.mz`, `reg_liveness.mz` | register allocation | internal |
| `peephole_*.mz` | peephole rewrite engine | internal |
| `opt_*.mz` (fold, strength, dce, cse, dse, gcp, licm, loop, unroll, evolution) | backend optimizer passes | `ocf_/osr_/odc_/ocs_/ods_/ogp_/oli_/olp_/oun_/oev__module(prog)` |
| `object_writer.mz` | deterministic assembly artifact (.rodata pool + text) | `obj_write(strings, functions_text, entry)` |
| `object_elf.mz` | ELF64 layout math + **the versioned `cc` assemble/link contract** | `elf_layout_strings`, `drv_assemble_link(target, asm, out)` |
| `main.mz` | backend CLI | `build/verify/selftest/explain/help` |
| `config.mz` | version/target/level registries | `mcfg_*` |

### 2.3 Bootstrap substrate (C++, `interpreter/`) — must remain during migration

- Interpreter + runtime builtins (verified in `interpreter/src/object.cpp`):
  `len args char ord echo print input typeof int float string push pop join
  slice index sqrt abs floor ceil round min max clamp sin… pow exp log
  http_get server_* socket_* sleep read_file write_file file_exists list_dir
  run shell run_mz run_c run_cpp run_py run_sh time time_ms clock_ms env fail
  exit assert assert_eq assert_ne assert_null`.
- Native modules (`interpreter/src/modules/`): `math json fs web http db
  template hash` (`mz_native.cpp` registry verified). `hash.sha256(str)` /
  `hash.sha256_bytes(arr)` provide digests over **byte-int arrays**.
- Production CLI (`interpreter/src/main.cpp`): `run build check new test fmt
  lint import dev diff serve repl errors explain doctor fix bg install pkg …`;
  `mz build` (verified §926–1003) bundles sources or invokes the embedded
  Rust native compiler (`mz_compile_native*`); `mz pkg build --format mzx`
  builds **MZXL library containers** (`mzx_container_encode`).
- Import resolution (verified `interpreter.cpp:576/894–938`): plain imports
  probe `./<n>.mz`, `./src/<n>.mz`, installed packages, native stdlib;
  `import a from "<path>.mz"` probes the path **relative to the process CWD**
  (first match wins); from-imports evaluate the module in a child
  environment, plain imports bind top-level symbols into the global scope.

### 2.4 Rust toolchain (`compiler/`, `cli/`, `mozhi-fast/`)

- `compiler/mzx/src/package.rs` (verified): the **MZX 2.0 program
  container** — `MZX\0` magic, 96-byte header, 4-string manifest (name,
  `mozhi/entry.mzx`, `mozhi-native-scalar`, `"3.12.0"`), 64-byte index
  (kind=1 verified MIR 1.0, target=0 arch-independent, payload sha256),
  checksum over `[0,64) + [96,end)`. `compiler/mzx/src/lib.rs`: the binary
  MIR 1.0 payload encoder (72-byte header, string table, typed slots,
  opcode stream, CRC32).
- `mz build --mode native` calls the embedded Rust native compiler.
- The Rust workspace is the interchange/MZX **oracle** for differential
  tests (per `docs/SELFHOST_POLICY.md` §6 the oracle must never be part of
  the Mozhi-only test path).

## 3. Existing APIs reused by this stage (no duplication)

- Full frontend pipeline via `driver.mz` (multi-file via `modload.mz`).
- Backend pipeline via `native/pipeline.mz pipe_build` — takes interchange
  **text**, returns assembly artifact (all text — no byte I/O needed).
- ELF assemble/link contract: `native/object_elf.mz drv_assemble_link` —
  returns `{program, args}` executed verbatim by a CLI; the driver will
  invoke it through the interpreter's `run()` builtin (substrate
  capability, the same way the Rust CLI executes it today).
- Digests: `hash.sha256_bytes` for container checksums.
- Interchange verification on both sides (`mc_module`, `mvf_module`).

## 4. Missing functionality / blockers (all verified experimentally)

1. **Byte-level file I/O does not exist in .mz.** Strings are C strings
   (`strlen` semantics): `read_file`/`write_file` truncate at the first
   `0x00`; `char(n)` accepts only `0..127`; `ord(s,i)` reads `0..255` from
   strings fine, so strings are byte-readable but **not** byte-writable.
   Every binary artifact (MZX 2.0 container, MZXL container, ELF) contains
   NUL bytes ⇒ a pure-.mz writer needs a new substrate API. **Exact missing
   API (implemented this stage, additive to the existing `fs` native
   module, sandbox rules unchanged):**
   - `fs.read_bytes(path) -> array of int 0..255` (error on missing file)
   - `fs.write_bytes(path, array_of_ints) -> null`
   Architecture is understood (byte-int arrays are already the `hash`
   module's I/O currency; the `fs` module already owns path sandboxing).
2. **The driver cannot compile its own sources yet.** Verified:
   `mzc.mz build driver.mz` fails at lowering with
   `SHM001 unsupported construct in the scalar MIR profile: 'array
   literal'` (driver/modload/semantic use map/array literals; the MIR v1
   scalar profile — shared with the production Rust toolchain, whose
   `Type` enum is Number/Bool/String/Owned/Ref only — has no array/map
   representation). Raising the profile is a production-format change,
   out of v3.20.0-compatibility scope ⇒ two-stage bootstrap is verified
   on the scalar corpus instead (see the bootstrap report), and this is
   recorded as **blocked: MIR profile needs array/map slots** (exact
   missing feature, upstream decision required).
3. **Import resolution is CWD-anchored**, so no single import form works
   from both package roots (documented in `native/opt_unroll.mz` header).
   Stage-5 consequence: cross-package imports between `selfhost/frontend`
   and `native/` must use path-qualified from-imports whose spelling
   matches the runner's CWD; the driver CLI therefore pins
   `cwd = selfhost/frontend` and reaches the backend through a
   subprocess contract, not through imports (except `opt_evolution.mz`'s
   existing frontend-side adapter, which works because it is only ever
   loaded from `selfhost/frontend`).
4. **Production `check` output is not byte-comparable** with the driver's
   (rich diagnostics with notes/docs URLs vs the driver's one-line
   `sev[CODE] file:l:c: msg`). Differential comparison uses exit-code
   agreement + diagnostic-code sets, not bytes (normalized comparison per
   mission §9).
5. **Pre-existing bug found during audit (fixed before implementation):**
   `native/opt_unroll.mz` called `olp_module()` bare — unresolvable under
   `selfhost/frontend` (from-import child envs), so the frontend O3 chain
   and `opt_equiv_test.mz` failed. Fixed by moving the post-unroll CFG
   cleanup to the two call sites that hold `olp_module` in scope
   (commit `4a03db9`); `opt_equiv_test` and the backend selftest are
   green after the fix.

## 5. Build limitations

- The interpreter binary must be rebuilt for the `fs` byte-I/O addition
  (`make -j` at repo root; C++ toolchain present in this environment).
- No cross-toolchains (arm64/riscv `gcc`) in this environment: native
  assembly for those targets is generated and verified structurally but
  not assembled/linked here; x86_64 `cc` is available end-to-end.
- No network in the sandbox for package installs; `json_native from
  "mozhi-json"` resolves through the in-repo package layout (verified:
  driver tests run without installs).

## 6. Implementation plan (this stage)

| Step | Content | Phase |
|---|---|---|
| S1 | `fs.read_bytes`/`fs.write_bytes` substrate API (C++, additive, sandboxed, documented) | B |
| S2 | `selfhost/frontend/binfmt.mz` — pure .mz byte helpers + CRC32 + SHA-256 wiring + MZX 2.0 container **encoder/decoder/verifier** (byte-exact with `compiler/mzx/src/package.rs`) | B |
| S3 | `selfhost/frontend/mirbin.mz` — binary MIR 1.0 payload encoder/decoder (byte-exact with `compiler/mzx/src/lib.rs`) | B |
| S4 | `driver.mz` extensions: `drv_build_file` gains `format` (`interchange|mzx|bin`) + `target`; backend dispatch through `pipe_build`; link step through the documented `cc` contract; build metadata; exit-code mapping | B/C |
| S5 | `mzc.mz` CLI: keep `check/build/export/verify`; add `run`, `build --format mzx`, `build --format bin --mode native --target <t>`, `inspect <file.mzx>`, `verify <file.mzx>`; diagnostics + exit codes 0/1/2 | C |
| S6 | Diagnostics: driver-side normalization to `[code, message, line, col]` everywhere; container codes reuse the PKG0xx registry (PKG001/PKG012 semantics preserved) | D |
| S7 | Differential suites: interchange parity through the driver path, MZX container cross-checks (encoder↔decoder, frozen Rust-produced fixture where the toolchain permits), CLI-level exit-code agreement with the production binary on the parity corpus | E |
| S8 | Two-stage bootstrap on the scalar corpus (documented profile boundary from §4.2) | F |
| S9 | Full test battery + regression tests for every bug found | G |
| S10 | Performance: driver compile path vs pinned v3.20.0 baseline, same methodology as `bench/perf_suite.py` (31 reps/3 warmup/median) | H |
| S11 | Documentation set under `docs/tera/` | I |

## 7. Test baseline at audit time (all run in this environment)

Frontend battery (`selfhost/frontend`, runner = bootstrap interpreter):
lexer, parser, semantic, mir, opt, **opt_equiv**, import, driver, parity,
safe, borrow, v2, selfhost_parse, selfhost_pipeline (7×6), opt_adapters —
**all pass** (after commit `4a03db9`).
Backend (`native/main.mz selftest`): **6/6**.
Known not-runnable-as-tests: `mir_check.mz`, `opt_copy_prop.mz` (modules,
not test programs); `corpus_*`/`native_parse_test`/`selfhost_dogfood_test`
require arguments or generate fixtures (used by their wrappers).

## 8. Compatibility contract kept

- `driver.mz`/`mzc.mz` existing signatures and verbs unchanged
  (additive only).
- Interchange v1/v2 document format unchanged (parity oracles still
  byte-match).
- MZX 2.0 program container layout byte-compatible with the Rust
  encoder/decoder; MZXL library containers remain the `pkg build` format
  (untouched).
- The C++ bootstrap binary remains the runner and fallback; nothing in
  `interpreter/` is removed; the only substrate change is the additive
  `fs` byte-I/O pair (§4.1).
