# Mozhi Self-Implemented Native Backend (`native/`)

The Mozhi-written backend is a native compiler **implemented in Mozhi itself**
(`.mz` modules under `native/`), driven by the C interpreter and wrapped by the
Rust CLI. It compiles the verified MIR interchange to GNU assembly for
AArch64, x86-64 and RISC-V (RV64), with an MIR-level optimizer, a structured
peephole optimizer and a linear-scan register allocator.

It is not a reimplementation of the Rust engine: the Rust toolchain remains the
default backend and the fallback for every failure path. The Mozhi backend is
an additional, independently verified code generation path.

## Architecture

```
app.mz ──(Rust frontend)──> verified MIR interchange (JSON, v1)
                                  │  the only Rust → Mozhi channel
                                  ▼
        native/pipeline.mz ── verify ── optimize (O0..O3, re-verified)
                                  │
        per function: target/<arch> selection ── peephole ── allocate ── emit
                                  │
                                  ▼
                     GNU assembly ──(cc / zig cc)──> native executable
```

Module map (prefixes are the API namespaces):

| Module | Role |
| --- | --- |
| `main.mz` | CLI driver: `build`, `verify`, `selftest`, `explain`, `help` |
| `config.mz` | versions, supported targets/levels, diagnostic codes (`mcfg_`) |
| `pipeline.mz` | orchestration; refuses instead of emitting wrong code (`pipe_`) |
| `mir_model.mz`, `mir_types.mz`, `mir_verify.mz` | MIR model + full verifier (`mvf_`); malformed input never compiles |
| `opt_passes.mz` | level dispatcher; every pass is re-verified, failing passes roll back (`ops_`) |
| `opt_constant_fold.mz`, `opt_strength_reduce.mz`, `opt_dead_code.mz`, `opt_loop.mz` | MIR-level folding, strength reduction, DCE, CFG simplification |
| `asm_instruction.mz` | structured instruction model: opcode, operands, defs/uses, memory, flags, control flow (`asm_`); unknown instructions are preserved conservatively |
| `peephole_main.mz`, `peephole_matcher.mz`, `peephole_effects.mz`, `peephole_rules.mz`, `peephole_rewrite.mz` | structured peephole over the instruction model (`pph_`, `pmt_`, `pef_`, `prl_`, `prw_`); deterministic and idempotent |
| `reg_model.mz`, `reg_liveness.mz`, `reg_allocator.mz` | register files, backward liveness + intervals, linear-scan allocation with spilling (`ra_`, `lv_`) |
| `target_arm64.mz`, `target_x86_64.mz`, `target_riscv64.mz` | per-arch instruction selection and emission (`t64_`, `t86_`, `trv_`) |
| `object_writer.mz`, `object_elf.mz` | rodata pooling, assembly artifact, build summary (`obj_`) |
| `util.mz` | small shared string/number helpers (`u_`) |

## Optimization levels

- **O0** — no optional optimization.
- **O1** — safe local simplifications (constant fold, strength reduce, DCE).
- **O2** — O1 + CFG simplification (constant branches, unreachable blocks) and
  liveness-based dead-assignment removal at the assembly level.
- **O3** — O2 iterated to a bounded fixpoint.

Every level re-runs the MIR verifier on its output; a pass that produces an
invalid module is rolled back (diagnostic `NAT004`) rather than emitted. A
level is enabled only because its differential tests pass; the peephole is
deterministic and idempotent (asserted by `selftest` and by the test suite).

## CLI

The Rust CLI drives the backend as a sandboxed subprocess:

```sh
mz build app.mz --backend=mozhi --target=arm64 --mode=native
mz build app.mz --backend=mozhi --target=x86_64 --mode=native
mz build app.mz --backend=mozhi --target=riscv64 --mode=native
mz build app.mz --backend=both  --target=arm64   # differential build + compare
mz build app.mz --backend=rust                  # default engine (fallback path)
mz export app.mz -o app.mir.json                # interchange only
```

- `--target` defaults to the host architecture; `--mode=native` is accepted for
  spec compatibility (`--backend=value` and `--backend value` both work).
- `--backend=both` compiles the same verified interchange through both
  backends, executes both programs and compares exit status, stdout and
  stderr. A mismatch fails the build. Cross targets run under qemu-user when
  `MOZHI_QEMU_AARCH64` / `MOZHI_QEMU_RISCV64` (or `qemu-aarch64` /
  `qemu-riscv64` on `PATH`) is available; otherwise execution is skipped and
  reported as such — assembly + link still verify the target pipeline.
- Cross assembly uses the target gcc when installed, else `zig cc` (found via
  `MOZHI_ZIG` or `PATH`).
- The backend needs the interpreter to run `native/main.mz`; it is discovered
  from `MOZHI_INTERPRETER`, `PATH`, or `interpreter/build/mozhi`.
- Without `--backend`, CLI behavior is exactly as before; `rust` stays the
  default.

The backend can also be driven directly:

```sh
interpreter/build/mozhi native/main.mz build app.mir.json \
    --target arm64 --opt O2 --out app.s
interpreter/build/mozhi native/main.mz verify app.mir.json
interpreter/build/mozhi native/main.mz selftest
```

## Interchange format

`mz export` writes the versioned interchange (`mozhi-mir-interchange`, v1):
functions with typed slot lists, basic blocks with structured terminators,
source-tagged instructions, string pool, entry point. The backend verifies the
format, version and full MIR semantics before anything else; malformed,
wrong-version or semantically invalid input is refused with a structured
diagnostic (`MIR002`) and nothing is written. Floats are outside the current
integer profile and are refused explicitly (`NAT003`) instead of miscompiled.

## Testing

```sh
make -C interpreter test          # full suite, includes the backend tests
python3 tests/native_mz_backend_test.py   # backend suite alone
```

The suite (`tests/native_mz_backend_test.py`) covers:

- differential matrix: 5 programs × {arm64, x86_64, riscv64} × {O0..O3},
  comparing observable behavior (exit status + stdout) of the native
  executables against the Rust engine; arm64/riscv64 execute under qemu;
- negative tests: uninitialized slot reads, dangling edges, wrong version,
  broken JSON — all refused;
- `verify` CLI; backend `selftest` (peephole idempotency, build determinism,
  verifier refusal);
- determinism: every (target, level) pair built twice must produce
  byte-identical assembly.

Successful compilation alone is never treated as proof of correctness.

## Benchmarks

```sh
python3 bench/native_backend_compare.py --reps 3
```

Measures the existing integer-subset benches (`bench/int_arith.mz`,
`bench/loop1m.mz`, `bench/funcalls.mz`, `bench/recursion.mz`) with medians of
repeated runs: run time of the Rust JIT image vs the Mozhi backend executables
per level, compile time, executable size and RSS (x86_64). On this profile the
native executables run several times faster than the JIT image and are ~600×
smaller (16 KiB vs ~10 MiB); exact numbers are in the run output and depend on
the machine.

## Known limitations and roadmap

Honest status (nothing here is claimed to be done that is not):

- **Integer profile only** — the interchange/refusal layer covers the scalar
  integer subset (no floats, no strings-as-values, no aggregates). Programs
  outside the profile are refused with diagnostics, never miscompiled.
- **Bootstrap** — the backend cannot yet compile its own source modules: the
  frontend's experimental scalar profile does not accept the strings, maps and
  imports the backend's own `.mz` sources use (`SRC001` on `mz export
  native/main.mz`). Full self-hosting stays on the roadmap until the frontend,
  MIR and runtime are stable enough to be verified targets themselves.
- **No object-file emission yet** — output is GNU assembly linked by cc/zig;
  direct ELF writing is stubbed in `object_elf.mz` as a summary generator.
- **Optimization coverage** — rule set and passes match spec section 5's
  initial seven rules; loop-invariant code motion and vectorization are future
  work.
- Cross execution requires qemu-user for arm64/riscv64 on non-matching hosts;
  without it, assembly is verified but execution is skipped (reported).
