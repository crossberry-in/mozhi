# MZ-Safe: Hybrid Memory Safety

Status on this branch: **Phase 0 (baseline and invariants), Phase 1 (ownership-only MIR)
and Phase 2 (loans/regions, NLL-style borrow checking) are implemented.** Phases 3-7 are
planned work with explicit gates. This document is the
dependency map and prioritized plan mandated before implementation. It is not a claim of
complete memory safety, and no Rust-equivalent guarantee is claimed: every guarantee below
is bounded to exactly what the current verifier checks and what the current tests cover.

Phase 2 landed on `feat/selfhost-mz-stage6` (SHF stage 6): the normative Rust verifier
gained `Type::Ref`, the `borrow_shared`/`borrow_mut`/`read_ref`/`end_borrow` opcodes and
`safety/loans.rs` (loan validity + conflict relevance), and the Mozhi side mirrors it in
`selfhost/frontend/{region,loan,borrow_check}.mz` + `mir_safety.mz`. Both sides agree
byte-for-byte on the frozen differential corpus, extended to 41 documents in SHF stage 7
(s35-s41 pin the loop-precision shapes; see `docs/SHF_STAGE7_REPORT.md`).

Stage 7 additions (branch `feat/selfhost-mz-stage7`, not merged):
- the Mozhi interchange writer emits version 2 for memory-bearing modules with the exact
  Rust field order, and the new `ml_from_interchange` reader validates v1+v2 explicitly;
- the structural verifier (`mir_check.mz`) and the driver's verify path accept v2
  documents (structural checks + the full safety verifier);
- source-level borrow syntax (stage 7 intrinsics `alloc_owned`/`move_from`/`drop_owned`/
  `borrow_shared`/`borrow_mut`/`read_ref`/`end_borrow`) lowers through the self-hosted
  frontend, and `mir_interp.mz` executes the memory profile with runtime ownership
  validation (use of moved value, double drop, expired borrows and copy-of-Ref traps);
- the frozen loop corpus documents prove the two-dataflow design already handles every
  provable loop shape; iteration-unsafe shapes stay rejected (fail-closed).

Target: `crossberry-in/mozhi`, baseline `main` @ `f6cb946` (workspace version `3.12.0`).
Working branch: `feat/mz-safe-hybrid-roadmap`.

## 1. Goals

- Safe-by-default hybrid memory model: ownership/borrowing as the default, tracing GC for
  explicitly managed shared/cyclic graphs, raw pointers only inside explicit `unsafe`.
- MIR is the canonical safety contract. The Rust verifier, the engine, and the Mozhi-side
  backend each independently validate safety invariants on every import path.
- The existing scalar native profile and all old MZX artifacts keep working unchanged.

Non-goals for the first release: moving collector, pointer arithmetic in safe code,
concurrent GC, automatic Owned-to-Gc conversion, and any complete-safety claim before all
escape paths are verified.

## 2. Audited baseline (verified on `f6cb946`, not taken from docs)

Workspace test baseline: **66 suites, 61 passed, 0 failed, 1 ignored** (`cargo test --workspace`).

Real implementations (line counts of `src/lib.rs`):

| Crate / module | Lines | Role |
| --- | --- | --- |
| `compiler/frontend` | 999 | Bounded scalar frontend: lexer, parser, lowering to MIR (`SRC001` errors) |
| `runtime/engine` | 624 | Lazy native execution of verified scalar MIR (Linux x64/AArch64) |
| `compiler/mzx` | 445 | MZX 1.0 bytecode + package 2.0 (scalar profile `mozhi-native-scalar`) |
| `compiler/mir` | 423 | Typed bounded MIR, `Module::verify()`, scalar types `Number/Bool/String` |
| `compiler/mir::interchange` | 910 | Interchange **v1**: strict fixed-order JSON, re-verifies on decode |
| `compiler/optimizer` | 178 | Local constant folding + CFG pruning; verifies before and after |
| `native/*.mz` | 27 modules | Independent Mozhi backend: `mir_verify.mz` re-validates every import |

Stub crates (13-line `TODO` files): `compiler/{semantic,lexer,parser,ast,codegen,diagnostics}`,
`compiler/backend/{llvm,wasm,c}`, `runtime/{memory,gc,threads,async,io,fs,net,time,process}`,
`cli`, `package`, `formatter`, `linter`, `language-server`, `debugger`, `repl`, `tools`.

## 3. Dependency map

```text
source .mz
  -> compiler/frontend          (scalar source -> MIR; unsupported syntax is an error)
     -> MIR Module::verify()    (canonical contract: types, CFG, reachability, must-init)
        -> compiler/optimizer   (verify -> transform -> verify)
        -> compiler/mzx         (MZX 1.0 / package 2.0; scalar profile only)
        -> mir::interchange v1  (strict JSON; decode re-runs verify; MIR002 family)
           -> native/*.mz       (Mozhi backend re-validates via mir_verify.mz, then codegen)
        -> runtime/engine       (Engine::with_code_limit: verify, then lazy JIT emit)
           -> compiler/main     (CLI: run/build/check/export/verify/inspect)
```

MZ-Safe inserts at four points:

1. `compiler/mir/src/safety/` — the normative verifier extension (Phase 1+: ownership;
   Phase 2: loans/regions; later: gc roots, unsafe provenance).
2. `mir::interchange` — versioned wire format; memory-bearing documents are **v2**;
   v1 stays byte-identical for scalar modules and old readers reject v2 explicitly.
3. `runtime/engine` — feature gate: rejects memory-bearing MIR with `MZS010` until the
   owned runtime lands (Phase 3+).
4. `native/mir_verify.mz` — already rejects unknown opcodes and unknown type tags by
   construction, which is the Mozhi-side feature gate until the Phase 2 port.

## 4. Hybrid language semantics

Value classes: `Copy` (scalars), `Owned<T>` (one logical owner, transfer on assignment),
`&T` / `&mut T` (shared/exclusive loans; Phase 2), `Gc<T>` (Phase 4), `RawPtr<T>`
(unsafe-only; Phase 5). Crossing ownership domains uses explicit conversions; values are
never silently moved between domains. Drop is deterministic on every supported exit edge;
double drop is rejected statically.

## 5. Phase plan and gates

| Phase | Scope | Gate | Status |
| --- | --- | --- | --- |
| 0 | Baseline + invariants + this document | baseline green; compat contract written | **done** |
| 1 | Ownership-only MIR: `Type::Owned`, `Move`, `Drop`, whole-local states, MZS diagnostics | ownership tests pass; no accepted double-drop or use-after-move; scalar behavior byte-identical | **done on this branch** |
| 2 | Loans/regions (NLL), escape checks; port to the Mozhi verifier (`selfhost/frontend/mir_safety.mz` + `loan.mz`/`region.mz`/`borrow_check.mz`) | Rust and Mozhi verifiers agree on the full differential corpus | **done on `feat/selfhost-mz-stage6`** |
| 3 | Owned runtime: checked allocator, drop glue, generation handles | leak/double-free/UAF suite; sanitizers where supported | **reference-evaluator layer done (stage 7)**: `mir_interp.mz` traps use-of-moved, double drop, use-after-drop, copy-of-Ref, expired borrows with MZS-coded diagnostics; the Rust engine (JIT) keeps the MZS010 gate until its heap model exists — see `docs/SHF_STAGE7_REPORT.md` remaining work |
| 4 | Non-moving precise mark-sweep GC, roots, safepoints, quotas | graph/cycle/stale-handle suites; forced collection at every safepoint | planned |
| 5 | `unsafe` blocks + FFI ownership contracts | all FFI misuse rejected or trapped at the boundary | planned |
| 6 | MZX safety sections, backend lowering, cross-backend rollout | old artifacts compat; differential backends; malformed-package fuzzing | planned |
| 7 | Default-on release, docs, benchmarks | all suites on supported targets; exact guarantees stated | planned |

## 6. Feature matrix (what rejects memory-bearing MIR)

| Component | Scalar-only MIR (v1) | Memory-bearing MIR (v2) |
| --- | --- | --- |
| `Module::verify()` (Rust) | accept/reject unchanged | full ownership verification (Phase 1 rules) |
| interchange writer | emits v1, byte-identical | emits v2 |
| interchange reader (Rust) | v1 as before | accepts v1 + v2, re-verifies |
| `runtime/engine` | executes (unchanged) | **rejects: `MZS010`** until Phase 3 |
| MZX 1.0 / package 2.0 | unchanged | **rejects: `MZS010`** (no scalar-profile representation) |
| `native/*.mz` backend | unchanged | **rejects**: unknown opcode / unknown type tag (until the Phase 6 backend rollout; the loan opcodes are outside the backend's frozen opcode set by construction) |
| old shipped readers | unchanged | reject v2 documents explicitly ("unsupported interchange version") |

## 7. Diagnostics

Stable codes (reserved set; each phase only emits what it can justify):

- `MZS001` use of moved value — Phase 1
- `MZS002` use of uninitialized value — Phase 1 (drop of never-initialized slot)
- `MZS003` conflicting mutable/shared borrow — Phase 2
- `MZS004` reference outlives owner — Phase 2
- `MZS005` use after drop / double drop — Phase 1
- `MZS006` unsafe operation outside unsafe block — Phase 5
- `MZS007` invalid GC root/handle — Phase 4
- `MZS008` invalid ownership-domain conversion — Phase 1 (copy of an Owned value)
- `MZS009` invalid FFI ownership contract — Phase 5
- `MZS010` unsupported memory operation for target/backend — Phase 1 (engine gate)

## 8. Compatibility contract

- Interchange **v1 documents and MZX 1.0 / package 2.0 artifacts are never reinterpreted**;
  their decoder paths and writer output stay byte-identical for scalar modules.
- Memory-bearing MIR requires interchange **version 2**. Old readers reject it by version
  check; new readers re-run the complete verifier after decode and never trust cached
  verification flags.
- Serialized safety metadata is untrusted by design: every v2 document is fully re-verified
  on decode; no host addresses, function pointers, or process-local handles are serialized.
- The runtime ABI is bumped only when the runtime contract actually changes; unsupported
  ABI versions are rejected explicitly.
- The scalar native profile must not regress; the optimizer and engine keep verifying
  before and after every transformation.

## 9. Phase 1 verification rules (whole-local ownership)

Per slot state: `Uninit | Init | Moved | Dropped`; joins produce `Maybe` when paths
disagree. Uses of `Moved`/`Dropped`/`Maybe` slots are rejected (`MZS001`/`MZS005`).
`Move(dst, src)` requires `src` initialized and both slots `Owned`; `Drop(slot)` requires
an initialized `Owned` slot and is rejected on `Moved`/`Dropped`/`Maybe` (double drop).
`Copy` of an `Owned` value is rejected (`MZS008`). Constants only flow into scalar slots.
`Owned` values cannot be parameters, call arguments, or return values in Phase 1, so no
cross-function ownership flow exists yet. Field-sensitive partial moves wait for aggregate
layout semantics (Phase 2+).

## 10. Phase 2 verification rules (loans/regions, whole-local NLL)

Wire additions (v2 documents only): slot tags `Ref:Shared:<scalar>` / `Ref:Mut:<scalar>`
and the opcodes `borrow_shared {dst,src,region}`, `borrow_mut {dst,src,region}`,
`read_ref {dst,ref}`, `end_borrow {ref}`. Rules, identical in both verifiers:

- A `Ref` slot is a function-local loan handle. It cannot be a parameter
  (`parameters must be Number`), a call argument (`MZS004 reference escapes into a call
  argument`), a return (`MZS004 reference escapes the function via return`), a branch
  condition or a scalar operand (`MZS003 reference used as a scalar operand`), and
  `copy`/`move`/`drop` of it are rejected (MZS003). A ref slot holds at most one loan.
- A loan is born at its `borrow_*` instruction with owner, mutability and a region tag
  (`region >= MAX_REGIONS=1024` is a MIR001 error). The tag names the region; the loan's
  lifetime is derived, not declared.
- **Validity** (forward must analysis, entry empty, intersecting joins): a loan is usable
  from birth until `end_borrow`. `read_ref` of an invalid loan is `MZS005 use of expired
  borrow`; `end_borrow` of an invalid loan is `MZS005 double end of borrow`. Loops that
  end a loan and use it later are conservatively rejected (fail-closed; documented).
- **Conflict relevance** (backward may-liveness, union joins): a loan is relevant from
  birth to its last use (`read_ref`) or its explicit `end_borrow` — the NLL interval. An
  unused loan dies immediately after its borrow, so a later `borrow_mut` of the same owner
  is accepted (same behavior as Rust NLL). At a CFG join a loan is relevant if relevant on
  any incoming path (the sound direction).
- Conflicts at each point: `borrow_mut` over any relevant loan on the owner is
  `MZS003 conflicting mutable/shared borrow`; `borrow_shared` over a relevant *mut* loan is
  the same error; shared+shared coexists. `move`/`drop`/`alloc_owned` re-init of an owner
  with a relevant loan on it is `MZS004 reference outlives owner`.
- Owner initialization at borrow time reuses the Phase 1 fact sets: dropped owner is
  `MZS005 borrow of dropped value`; moved owner is `MZS001 borrow of moved value`;
  otherwise uninitialized is `MZS002 borrow of uninitialized value`.
- The engine, MZX and the native backend still reject memory-bearing modules (MZS010 /
  unknown-opcode gates); the scalar fast path is unchanged, and all Phase 1 verdicts are
  preserved byte-for-byte (s01-s15 of the frozen corpus).
- Stage 7 note: the Mozhi-side STRUCTURAL verifier (`mir_check.mz`) grew full v2 typing
  (it no longer rejects loan opcodes as unknown — it types them, mirroring the Rust
  typing table). The structural layer never accepted or rejected on ownership grounds;
  its verdict flip is documented in `docs/SHF_STAGE7_AUDIT.md` §3. The feature gates for
  components that cannot EXECUTE memory-bearing modules are unchanged.
