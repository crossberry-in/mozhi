# Stage 5 — Implementation Report

Branch: `tera/3.20.0-tera-driver` (base `tera/3.20.0-tera-foundation` at
`60341a3`). Status labels: COMPLETED / VERIFIED / PARTIALLY COMPLETED /
BLOCKED / NOT IMPLEMENTED. Companion: `STAGE5_SOURCE_AUDIT.md` (what
existed before), `STAGE5_TEST_REPORT.md` (test evidence),
`STAGE5_BOOTSTRAP_REPORT.md` (self-hosting), `STAGE5_PERFORMANCE.md`
(costs).

## 1. Architecture implemented — COMPLETED

The Pure-Mozhi driver now covers the full mission §4 pipeline:

```
Source (.mz)
  ↓ driver.mz (drv_compile_file: modload.mz import closure → merged AST)
Lexer (lexer.mz lx_lex)
Parser (parser.mz pa_parse)
AST
Semantic Analysis (semantic.mz se_check)
MIR Generation (mir.mz ml_lower)
MIR Verification (mir_check.mz mc_module / mir_safety.mz msf_verify)
Optimization Pipeline (opt.mz oft_run, O0–O3, re-verified after every pass)
Backend Selection (target x86_64 | arm64 | riscv64 → native/pipeline.mz)
Code Generation (instruction selection → peephole → regalloc → emit)
Linking (the versioned cc contract printed by native/main.mz linkcmd)
  → Executable  |  MZX 2.0 container  |  interchange document
```

Output formats (all selectable from `mzc.mz`):
- **interchange v1/v2 JSON** (existing, unchanged — parity oracles still
  byte-match),
- **MZX 2.0 program container** (new: `--format mzx`) — binary MIR 1.0
  payload wrapped per `compiler/mzx/src/package.rs`,
- **native executable** (new: `--format bin --mode native`) — the .mz
  backend emits assembly for the selected target; assemble+link runs
  through the cc contract whose single source stays `native/object_elf.mz`
  (printed by the new `linkcmd` verb, consumed by the driver — no second
  copy of the linker lines),
- **execution** (new: `mzc.mz run`) — the verified module executes on the
  reference MIR evaluator (`mir_interp.mz`).

## 2. Existing APIs reused (no duplication) — VERIFIED

- Frontend pipeline: `lx_lex`, `pa_parse`, `se_check`, `ml_lower`,
  `mc_module`, `msf_verify`, `oft_run`, `mo_merge_program` — untouched.
- Backend pipeline: `pipe_build` (verify → optimize → select → peephole →
  regalloc → emit) — untouched.
- Digests: native `hash.sha256_bytes` (substrate primitive).
- Diagnostics: existing code families extended, none renamed
  (DRV0xx driver-level, SHX/SHP/SHS/SHM pipeline stages, MZX001 binary
  payload/budget, PKG001 container structure, PKG012-class checksum
  wording, NAT/BLD pass through from the backend verbatim).

## 3. New APIs introduced — COMPLETED

| API | Where | Contract |
|---|---|---|
| `fs.read_bytes(path) → [int 0..255]` | `interpreter/src/modules/mz_fs.cpp` | byte-exact read under the existing fs path sandbox; error object on failure |
| `fs.write_bytes(path, bytes) → null` | same | validates every byte is an int 0..255; atomic-ish single fwrite |
| `bf_*` (581 lines) | `selfhost/frontend/binfmt.mz` | byte helpers, u16/u32/u64 LE fields, byte-wise CRC-32, SHA-256 wiring, MZX 2.0 encode/decode/verify, `bf_is_mzx_path` shape probe |
| `mb_*` (796 lines) | `selfhost/frontend/mirbin.mz` | binary MIR 1.0 payload encode/decode with the production budget set (256 fns / 256 slots / 32 params / 4096 blocks / 100k insts / 1024 strings / 64 KiB per string / 1 MiB table / 1 GiB file) |
| `drv_build_mzx`, `drv_build_bin`, `drv_run_file`, `drv_inspect_mzx`, `drv_verify_file`, `drv_verify_mzx` | `selfhost/frontend/driver.mz` | additive driver records; existing `drv_*` signatures untouched |
| `mzc.mz` verbs `run`/`inspect`, `build --format mzx`, `build --format bin --mode native`, `verify` shape dispatch | `selfhost/frontend/mzc.mz` | exit codes 0/1/2 preserved; unknown verbs still exit 2 |
| `linkcmd <target> --asm --out` | `native/main.mz` | prints `{"program","args"}` from `object_elf.mz drv_assemble_link` |

## 4. Substrate change policy — COMPLETED (one additive change)

The audit's §4.1 blocker was exact: .mz strings are C-string terminated
(`read_file`/`write_file` truncate at NUL, `char()` is 0..127), so binary
artifacts could not round-trip. The fix adds the byte counterpart of the
existing text pair to the existing `fs` module (sandbox unchanged,
validation explicit). Nothing was removed from the substrate; the C++
bootstrap binary remains the runner and the fallback toolchain.

## 5. Differential evidence — VERIFIED

- **Container byte-identity**: the driver's encoder over the eight frozen
  production interchanges produces containers byte-identical with the
  production Rust toolchain's writer (`compiler/mzx/src/package.rs`).
  Frozen reference containers: `selfhost/frontend/parity/mzx_oracle/*.mzx`
  (produced once by the production toolchain via
  `mozhi-mir from_interchange` → `mozhi-mzx package::encode`; the harness
  source is documented below, the fixtures are frozen so the Mozhi-only
  test path never invokes the production toolchain).
- **Verifier parity**: every structural refusal of the production reader
  reproduces in `binfmt.mz` (magic, versions, ABI, canonical offsets,
  reserved zeros, manifest validity, artifact index, payload digest,
  container checksum). Every single-byte corruption of a valid container
  is refused (18 sampled positions across header/checksum/index/payload).
- **Payload round trip**: binary MIR 1.0 decode rebuilds the module map
  exactly (entry, string table, per-function shapes); float_bits
  constants survive as exact bit patterns.
- **Compiled-form agreement**: `mzc.mz run` output equals the substrate
  interpreter's output for the same source; the driver-built native
  executable's output equals the substrate interpreter's output for the
  same source (`tests/stage5_driver_cli.sh`).
- **Interchange parity (pre-existing) re-verified**: `parity_test.mz`
  byte-identity on the eight accepted corpus programs, unchanged by this
  stage.

Fixture provenance (documented per `docs/SELFHOST_POLICY.md` §6): the
oracle containers were generated with a one-off harness that calls
`mozhi_mir::interchange::from_interchange` +
`mozhi_mzx::package::encode` on the frozen interchange JSONs — the
production readers and writer, not hand-built bytes. The harness lives
outside the repo (a throwaway cargo crate depending on the two in-repo
crates); the frozen `.mzx` files are the only thing the test suite reads.

## 6. Known limitations — PARTIALLY COMPLETED (documented, not hidden)

1. **Self-compilation is blocked at the shared MIR profile** (see
   `STAGE5_BOOTSTRAP_REPORT.md`): array/map literals (SHM001) and
   substrate builtin calls (SHM008) are outside the v1 scalar profile
   that the production toolchain shares. The driver's own 14 sources all
   pass lex/parse/semantic over their merged import closures.
2. **The driver's container verbs run inside the fs module's path
   sandbox** (rooted at the invocation directory): artifact paths must
   stay under it, and any path containing `..` is rejected by the
   sandbox itself. The interchange text path (global `write_file`) is
   not sandboxed — the asymmetry is inherited from the substrate's
   builtin/fs split and is documented, not silently worked around.
3. **`arm64`/`riscv64` native output is generated and verified
   structurally but not assembled/linked in this environment** (no
   cross-toolchains). x86_64 is exercised end-to-end.
4. **The CLI is a fresh process per invocation** and the driver's import
   closure load now costs ~31 ms more than the pre-tera closure (see
   `STAGE5_PERFORMANCE.md` for the measured table and the follow-up
   options).
5. **MZXL library containers** (the `pkg build --format mzx` format) are
   a different container family and are deliberately NOT handled by the
   program-container reader — the reader refuses them with the magic
   mismatch, mirroring the production reader's behavior.

## 7. Blockers — BLOCKED (exact missing APIs)

1. Full driver-on-driver compilation needs the MIR profile to gain
   array/map slots (and a bounded plan for substrate builtins in the MIR
   function universe). This is a **production-format change** — the Rust
   toolchain's interchange/binary formats and verifier must move first;
   out of scope while v3.20.0 stays the compatibility baseline.
2. Byte-for-byte `.mzx` inspection of MZXL library containers would need
   a second reader (library exports live in the metadata, not the MIR
   payload); the driver's scope here is the program container.

## 8. Commit map

| Commit | Content |
|---|---|
| `4a03db9` | fix(opt): post-unroll CFG cleanup at the call sites (pre-existing frontend O3 breakage) |
| `3aa35c9` | audit: stage5 compiler architecture |
| `2b6aa20` | feat: binary codecs, driver formats, CLI verbs |
| `f83198c` | test: two-stage bootstrap verification |
| `abed1f0` | test: stage5 driver CLI end-to-end suite |
| (this) | docs: stage5 implementation/performance/test/bootstrap reports + bench artifact |
