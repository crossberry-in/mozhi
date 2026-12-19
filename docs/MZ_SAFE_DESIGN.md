# MZ-Safe: Hybrid Memory Safety Design

Status: Proposed architecture and implementation roadmap (not an implementation claim).
Target repository: `crossberry-in/mozhi`
Baseline inspected: `main`, workspace version `3.12.0`
Working branch: `feat/mz-safe-hybrid-roadmap`

## 1. Goals

Implement a safe-by-default hybrid memory model:

- Ownership and borrowing are the default for ordinary values and resources.
- Tracing garbage collection is available for explicitly managed shared/cyclic object graphs and dynamic runtime values.
- Raw pointers and unchecked memory operations are restricted to explicit `unsafe` scopes and audited FFI boundaries.
- MIR is the canonical safety contract. Compiler construction, MZX decoding, and every backend must independently validate safety invariants.
- Preserve the existing scalar native profile and old MZX artifacts while introducing new memory-bearing MIR as a versioned capability.

Non-goals for the first release: a moving collector, arbitrary pointer arithmetic in safe code, concurrent GC, automatic conversion of arbitrary owned values into GC values, and claims of complete Rust-equivalent safety before all escape paths are verified.

## 2. Hybrid language semantics

### 2.1 Value classes

1. `Copy`: numbers, booleans, and other explicitly trivial immutable values.
2. `Owned<T>`: one logical owner; assignment transfers ownership unless T is Copy.
3. `&T`: shared immutable borrow; any number may coexist, but no mutable borrow may overlap.
4. `&mut T`: exclusive mutable borrow; no other live borrow may overlap.
5. `Gc<T>`: traced, managed handle for shared/cyclic object graphs. Cloning a Gc clones a handle, not the object.
6. `RawPtr<T>`: unsafe-only FFI/interoperability representation; cannot be dereferenced in safe code.

Do not silently change a value from Owned to Gc. Crossing between ownership domains must use explicit constructors/conversions with documented rooting and lifetime rules.

### 2.2 Default allocation policy

- Stack/local scalar values: stack slots.
- Unique, acyclic objects and resources: ownership plus deterministic Drop.
- Shared/cyclic graphs, long-lived dynamic object graphs, and explicitly requested managed values: Gc heap.
- FFI buffers: explicit owner/borrow contract, length, alignment, mutability, and release callback/allocator identity.
- No safe reference may outlive its owner or point into movable/unrooted GC storage.

### 2.3 Drop and exception/panic behavior

Drop is deterministic on normal scope exit and all compiler-supported early-return paths. Define panic/unwind behavior before enabling unwinding; until then, generated cleanup must run on every supported exit edge. Drop glue must be idempotence-safe at the runtime boundary, but the language must reject double-drop statically.

## 3. Repository change map

Existing crates/files verified on the inspected branch:

- `compiler/semantic/src/lib.rs`: currently a stub.
- `compiler/mir/src/lib.rs`: typed bounded MIR; current types are Number, Bool, String; verifies CFG, slot types, and must-initialization.
- `compiler/mir/src/interchange.rs`: MIR interchange v1; current type vocabulary is scalar-only.
- `runtime/memory/src/lib.rs`: currently a stub.
- `runtime/gc/src/lib.rs`: currently a stub.
- `runtime/engine/src/lib.rs`: native lazy execution of verified scalar MIR.
- `native/mir_model.mz` and `native/mir_verify.mz`: Mozhi-side MIR model and independent verifier.

Proposed additions (new files; not present at baseline):

### Compiler

- `compiler/semantic/src/ownership.rs`: ownership environments, move paths, partial moves.
- `compiler/semantic/src/borrow_check.rs`: shared/exclusive loans and conflict detection.
- `compiler/semantic/src/lifetime.rs`: region constraints and escape checks.
- `compiler/semantic/src/drop_elab.rs`: cleanup/drop elaboration on every CFG exit.
- `compiler/mir/src/safety/mod.rs`: safety verification entry point and policy.
- `compiler/mir/src/safety/ownership.rs`: initialized/moved/dropped state analysis.
- `compiler/mir/src/safety/loans.rs`: loan creation, use, conflict, and ending.
- `compiler/mir/src/safety/regions.rs`: reference-region and escape validation.
- `compiler/mir/src/safety/gc.rs`: GC handle and root invariants.
- `compiler/mir/src/safety/unsafe_blocks.rs`: unsafe operation provenance and boundary checks.
- `compiler/mir/src/safety/diagnostics.rs`: stable diagnostic codes and source spans.

### Runtime

- `runtime/memory/src/allocator.rs`: checked allocation layouts and allocator identity.
- `runtime/memory/src/arena.rs`: scoped arenas for compiler/runtime temporary allocations.
- `runtime/memory/src/owned.rs`: owned allocation header and deterministic destruction.
- `runtime/memory/src/handle.rs`: generation-checked handles; no raw address exposed to safe code.
- `runtime/memory/src/safepoint.rs`: root publication and collection coordination.
- `runtime/gc/src/heap.rs`: non-moving managed heap.
- `runtime/gc/src/roots.rs`: explicit roots and stack-map scanning.
- `runtime/gc/src/mark.rs`: bounded tracing mark phase.
- `runtime/gc/src/sweep.rs`: sweep and finalization.
- `runtime/gc/src/generational.rs`: nursery/old-generation policy after baseline collector is stable.
- `runtime/gc/src/write_barrier.rs`: remembered-set barrier for old-to-young references.

### Mozhi implementation and package

- `native/mir_safety.mz`: Mozhi implementation of MIR safety checks, mirroring the normative Rust verifier.
- `packages/mz-safe/`: reusable Mozhi package for safe handles, checked slices, and safety test helpers. Confirm the current package manifest/API before publishing it to a registry.
- `tests/memory_safety/`: compile-fail, runtime, MZX corruption, GC, and FFI test suites.

Do not add all modules as empty stubs. Add one module only with its tests and caller integration.

## 4. MIR and interchange design

Extend MIR in a versioned way. Candidate type kinds:

- `Owned(type_id)`
- `Ref(type_id, Shared | Mutable, region_id)`
- `Gc(type_id)`
- `RawPtr(type_id, Mutability)` (unsafe-only)

Candidate explicit operations:

- `Move(dst, src)`, `BorrowShared(dst, src, region)`, `BorrowMut(dst, src, region)`
- `EndBorrow(loan_id)`, `Drop(slot)`
- `AllocOwned(dst, type_id)`, `GcAlloc(dst, type_id)`
- `GcLoad(dst, handle, field)`, `GcStore(handle, field, value)`
- explicit unsafe-region metadata for raw-pointer operations

The verifier must check every operand index, type, region, loan identity, dominance/use ordering, ownership state, and GC root requirement. Reject unknown safety opcodes and unknown type tags. No host addresses, function pointers, or process-local handles may be serialized into MZX.

The current interchange is v1 and scalar-only. Introduce a new interchange version for memory-bearing MIR; do not reinterpret v1 fields. The Mozhi-side verifier must implement the same accepted/rejected rules as Rust. Differential tests must compare both verifiers over the same fixtures.

MZX compatibility:

- Keep existing MZX 1.0 and package 2.0 decoding behavior unchanged.
- Add a versioned safety section or a new package minor/major only after the wire-format design is reviewed.
- Never trust serialized `verified=true` flags; decode then rerun the complete verifier.
- Bump runtime ABI only when the runtime contract actually changes; reject unsupported ABI versions explicitly.
- Keep the existing scalar-only native target working while memory-bearing instructions are feature-gated until every backend supports them.

## 5. Borrow checker algorithm

Start with a conservative non-lexical-lifetime dataflow checker:

1. Build CFG predecessors/successors from MIR blocks.
2. Compute reachability and dominators.
3. Track each move path as Uninitialized, Initialized, Moved, or Dropped.
4. Create a loan at each borrow operation; track its region and uses.
5. End loans at last use where proven; otherwise conservatively keep them live to the region end.
6. Reject shared/mutable conflicts, mutation while shared-borrowed, move while borrowed, use-after-move, use-after-drop, and references escaping their owner.
7. Insert explicit EndBorrow and Drop operations before backend lowering.
8. Re-run the verifier after optimization and after MZX decoding.

Begin with whole-local move paths. Add field-sensitive partial moves only after aggregate layout and destructuring semantics are defined. No unsafe lifetime inference.

## 6. Garbage collector design

First collector: non-moving, stop-the-world, precise mark-sweep.

- Handles contain slot/index plus generation; stale handles fail validation.
- Roots come from compiler-emitted stack maps at verified safepoints and explicit host roots.
- Managed objects contain type/layout descriptors and trace metadata.
- Every Gc field write uses a write barrier once generations are enabled.
- Finalizers cannot resurrect objects in the initial version.
- Allocation quotas, heap quotas, overflow checks, and deterministic out-of-memory errors are mandatory.
- Collection is allowed only at declared safepoints; no collection while unregistered raw pointers into the heap exist.
- Do not use conservative stack scanning as a substitute for precise roots.

Generational collection is Phase 2 of GC, after mark-sweep correctness. Concurrent and moving collection are out of scope initially.

## 7. Unsafe and FFI contract

- `unsafe` is explicit and lexically scoped.
- Every unsafe operation must have a reason and a narrowly scoped block.
- Safe code cannot dereference RawPtr or manufacture references from integer addresses.
- FFI declarations specify ABI, ownership (borrow/take/return), nullability, length, alignment, mutability, thread-safety, and allocator/release function.
- A pointer borrowed from the caller is valid only for the call unless a documented retain/release contract says otherwise.
- Never free memory using a different allocator than the one that allocated it.
- Validate pointer/length pairs, alignment, bounds, and nullability at the boundary.
- Keep the existing module rule that host and module allocations are freed by their owning allocator.

## 8. Implementation phases and gates

### Phase 0 — Baseline and invariants

- Capture current workspace tests and native scalar behavior.
- Document current MZX 1.0/package 2.0 and interchange v1 compatibility fixtures.
- Define source syntax and type rules before parser changes.
- Add a feature matrix so unsupported backends reject memory-bearing MIR rather than silently accepting it.

Gate: baseline green; compatibility fixtures committed.

### Phase 1 — Ownership-only MIR

- Implement move paths, Copy vs Move, definite initialization, use-after-move, explicit Drop.
- Implement drop elaboration for return, branch, and early exits.
- Add compile-fail diagnostics and MIR verifier tests.
- Keep GC and raw pointers disabled.

Gate: all ownership tests pass; no generated double-drop or use-after-move.

### Phase 2 — Borrowing and lifetimes

- Add shared/exclusive loans, NLL last-use analysis, region constraints, escape checks.
- Add reborrow rules and conservative partial-move policy.
- Port the normative checks to `native/mir_safety.mz` and run differential fixtures.

Gate: Rust verifier and Mozhi verifier agree on all valid/invalid fixtures.

### Phase 3 — Owned runtime

- Implement checked allocator, allocation headers, allocator identity, deterministic Drop.
- Add checked slices and generation-checked handles.
- Connect runtime ownership operations to MIR lowering and native backend helpers.

Gate: stress tests, sanitizer runs where supported, leak/double-free/use-after-free regression suite.

### Phase 4 — Precise GC

- Implement non-moving mark-sweep, roots, stack maps, safepoints, quotas.
- Add explicit Gc<T> type and ownership-domain conversion rules.
- Add write barriers and generational collection only after base collector passes.

Gate: randomized object graph tests, forced collection at every legal safepoint, stale-handle tests, no missing roots.

### Phase 5 — Unsafe FFI

- Add unsafe block syntax/semantic checking.
- Add declarative FFI ownership contracts and boundary validation.
- Add tests for allocator mismatch, null, length overflow, misalignment, retained borrowed pointer, and double release.

Gate: all FFI misuse cases rejected or safely trapped at the boundary.

### Phase 6 — MZX and backend rollout

- Version MIR interchange and MZX safety sections.
- Revalidate after decode; do not trust cached verification.
- Add native backend lowering for ownership and GC operations.
- Keep unsupported backends rejecting these modules.
- Verify ARM64 and x86_64 independently.

Gate: cross-backend differential tests, old artifact compatibility, malformed package fuzzing.

### Phase 7 — Default-on release

- Enable ownership/borrow checks by default.
- Keep GC opt-in by type/domain until semantics and performance are proven.
- Require explicit unsafe for raw FFI.
- Publish the reusable `mz-safe` package after its manifest and ABI are validated.
- Add docs, diagnostics, migration notes, and benchmark reports.

Gate: all safety suites pass on supported targets; no unresolved soundness issue; release notes state exact supported guarantees.

## 9. Required test matrix

Compile-fail:
- use-after-move, double move, use-after-drop
- mutable aliasing, shared-plus-mutable conflict
- mutation while shared-borrowed
- move while borrowed
- dangling reference and return-local-reference
- partial move followed by whole-value use
- invalid GC/owned cross-domain escape
- raw pointer dereference outside unsafe

Runtime:
- exactly-once Drop on every control-flow exit
- allocator identity and allocation layout validation
- bounds, alignment, and checked arithmetic
- stale generation handle rejection
- GC roots across calls and safepoints
- cycles reclaimed by tracing GC
- write-barrier remembered-set correctness
- OOM and heap-quota behavior

Artifact/security:
- malformed type/region/loan IDs
- forged safety metadata
- unknown opcode/type tag
- integer overflow in sizes and offsets
- truncated/oversized MZX sections
- old MZX compatibility
- differential Rust/Mozhi verifier corpus
- fuzzing of MIR interchange and MZX decoding

Performance:
- scalar-only baseline must not regress materially
- owned allocation and Drop overhead
- borrow checking compile-time cost
- GC pause time, allocation throughput, and peak heap
- ARM64 and x86_64 measurements separately

## 10. Diagnostics

Reserve stable diagnostics, for example:

- `MZS001`: use of moved value
- `MZS002`: use of uninitialized value
- `MZS003`: conflicting mutable/shared borrow
- `MZS004`: reference outlives owner
- `MZS005`: use after drop
- `MZS006`: unsafe operation outside unsafe block
- `MZS007`: invalid GC root/handle
- `MZS008`: invalid ownership-domain conversion
- `MZS009`: invalid FFI ownership contract
- `MZS010`: unsupported memory operation for target/backend

Diagnostics must include source span, binding/loan origin, and the conflicting use location where available.

## 11. Engineering constraints

- Preserve the native-only runtime model; do not add a JavaScript or Node.js runtime dependency.
- Keep existing MZX and scalar native workflows compatible.
- Use Mozhi itself for the Mozhi-side verifier and reusable safety helpers wherever practical; keep Rust compiler verification as the trusted compiler-side implementation.
- Each new reusable feature should be packaged as `mz-safe`, tested by importing it in real Mozhi programs, and only then considered for registry publication.
- Do not claim Rust-equivalent memory safety until every safe operation, optimizer transformation, backend lowering, FFI path, and deserialization boundary preserves the invariants.
