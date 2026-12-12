# Runtime performance: incremental architecture decision

## Scope and baseline

This is an incremental optimization, not a language rewrite, new language mode,
or replacement of the shipped interpreter. Performance targets are goals, not
promises. This checkout arrived with substantial pre-existing uncommitted changes;
`HEAD` alone does not identify the measured baseline. Baseline binaries were built
from the starting working tree before either optimization. Reports include their
SHA-256 identities, a source-tree fingerprint, toolchain version, raw samples,
workload hashes and machine metadata. Previous work was not reverted or bundled
into the performance implementation commit.

The repository was surveyed across `interpreter/`, `mozhi-fast/`, the top-level
compiler/runtime crates, standard libraries, npm CLI, tests, and both benchmark
directories. Not every file or platform has been exhaustively audited.

## Public CLI and release scope

Mozhi 3.10.0 exposes one public CLI: `mozhi`, alias `mz`. Its npm Linux
executables contain the internal native compiler, invoked through
`mozhi build` / `mz build`. The standalone VM paths used in this report and
the benchmark harness are contributor tools, not a second language or a
required user installation. See [single-CLI architecture](SINGLE_CLI.md).
Historical before/after measurements below retain their original scope;
publishing 3.10.0 does not complete the partial benchmark matrix.

## Existing execution architecture

1. **C interpreter (`interpreter/`)**: lexer/parser produce heap-owned AST nodes;
   evaluation recursively walks them. Numeric values are boxed `Object`s,
   environments are linked binding lists and linked scope chains. Objects,
   environment shells and entries already have thread-local pools. Integer math
   already has checked int64 fast paths and overflow-to-float promotion. Arrays
   and maps have shared-reference behavior in the evaluator. Native C modules
   implement fs, JSON, math, HTTP, SQLite and other APIs. This path backs the
   published CLI; it remains the compatibility reference.
2. **Rust stack VM (`mozhi-fast/`)**: compiles a separate parser's AST into stack
   opcodes. Chunk name tables already assign each variable a numeric index,
   but evaluation previously converted every access back to a string-keyed
   `HashMap`. Calls create environments and discover function chunks by
   name/parameters; closures capture snapshots. Values use an enum, with `Rc`
   and `RefCell` for mutable containers. Bytecode can be serialized and loaded.
   It is not a complete drop-in replacement for the C runtime.
3. **Native build (`mozhi-fast/src/native_build.rs`)**: a strict numeric subset
   emits C and invokes the host compiler for an actual machine-code executable.
   It is not a general native package ABI. Dynamic imports, strings/collections,
   full standard library and general closures are not compiled by this path.
4. **Top-level workspace**: many `compiler/` and `runtime/` crates, including
   LLVM/native backends, are placeholders. Their names are not evidence of
   implemented optimization passes or working runtime features.

## Profiling and top five costs

`benchmarks/results/profile-c-before.txt` contains a gprof capture of the
10-million-iteration arithmetic workload, using `-O2 -g -pg`. Its flat profile
records 120,000,015 expression evaluations, 160,000,024 object releases,
70,000,003 integer constructions and 50,000,007 environment reads.
Profiling instrumentation is **not** used for benchmark timings.

Priorities based on those call counts, sampled self time, static inspection and
separate function/recursion workloads:

1. Repeated AST evaluation/type dispatch (about 28% sampled self time).
2. Boxed-object ownership and construction (object_free about 11%, integer
   construction about 9%; additional allocation/initialization work is inlined).
3. Infix evaluation, including repeated checked arithmetic/type dispatch
   (about 14% sampled self time).
4. Binding lookup: tens of millions of linked-list lookups in C, plus repeated
   string hashing/name allocation in the Rust VM's already-indexed bytecode.
5. Function/frame setup: captured-environment copying, call argument vectors,
   parameter bindings and linear function-chunk lookup, especially in recursion.

Sampling is coarse (10 ms ticks), and inlining/identical-code folding produces
some misleading symbol labels such as `builtin_socket_send` in this arithmetic
profile. Those rows do **not** imply networking occurred and are not used as
network attribution. These are workload-specific priorities, not a claim that
five functions dominate every application.

## Optimization 1: indexed VM local frames

No opcode encoding, bytecode version, parser syntax, public Value or Env format
changes are required. At VM construction, each chunk is classified by whether it
contains a backward branch. Loop-bearing chunks allocate one indexed local-value
vector per invocation. Each slot corresponds to the existing interned name index:

- `GetVar`: read a populated slot directly; otherwise perform the existing
  environment/builtin fallback. Inherited/builtin misses are not cached.
- `SetVar`: update the indexed local slot, avoiding per-iteration string
  allocation and hash-map insertion. Stack behavior remains unchanged.
- Immediately before closure snapshots or module imports, synchronize locals
  back to the original environment representation.
- After an import, refresh slots to account for overwritten aliases.
- On **both success and error**, flush locals back to the caller-owned environment.
  This preserves partial-module/error behavior as well as normal module exports.
- Straight-line/tiny recursive frames retain the map-based path, without the
  slot-vector allocation. That fallback also avoids a redundant temporary clone
  of the variable name on `SetVar`.

The first candidate applied slots to every frame. It improved loops but slowed
100k recursion from 1.268 s to 1.553 s in the initial experiment. It was rejected
as the final design. The adaptive candidate removed that measured regression.
Raw experiment reports are retained, including unfavorable results.

This is indexed-local evaluation in an existing **stack VM**, not a new
register-based VM, JIT, inline cache for object shapes or native integer compiler.
It uses safe Rust only, no pointer caches or environment invalidation assumptions.

## Optimization 2: C scalar constructor initialization

Split pooled shell allocation from payload initialization. `object_int_new` and
`object_float_new` initialize exactly their active scalar field instead of first
clearing the entire object union. Public `object_new` still clears the whole
union. Container/function/native constructors still use that public zeroing
contract. Reference counts, allocation pools, numeric overflow, ownership and
error messages are unchanged. No in-place scalar mutation or singleton-integer
refcount tricks are introduced.

This is a small, portable C change; most interpreter overhead remains. String
operations do not meaningfully benefit and must not be advertised as accelerated.

## Options investigated and decisions

| Option | Status / decision |
| --- | --- |
| Bytecode compilation | Already implemented in the Rust VM; benchmark precompiled `.mzb` separately. |
| Register VM | Deferred: opcode/serialization/compiler rewrite is larger than a safe first increment. Indexed locals capture part of its variable-access benefit now. |
| Opcode dispatch | Existing Rust enum match retained; no platform-specific computed goto or unsafe dispatch. |
| Constant folding, DCE, CSE | Deferred until purity, overflow, side effects, error order and diagnostics are formalized. Host C optimizer optimizes the existing native subset. |
| Loop optimization | Indexed locals remove repeated binding overhead; no loop output is hardcoded or work skipped in Mozhi. |
| Integer fast paths | Already checked/exact in C; preserve behavior. Rust VM uses float conversions in several operations and has existing numeric gaps. |
| Variable lookup / caching | Indexed locals implemented; lexical Env fallback retained. No object-shape caching yet. |
| Function calls | Avoid slot setup on straight-line frames and a redundant name clone. General call-frame/chunk identity redesign deferred. |
| Allocation | Scalar initialization reduction implemented in C; existing pools/refcounting retained. |
| GC / memory management | No new GC or ownership semantics. Closure cycles/process-lifetime retention remain pre-existing limitations. |
| LLVM / Cranelift | Not selected for this increment: dependency/toolchain/platform cost and no implemented general runtime ABI. LLVM crates in the root workspace are stubs. |
| Native compilation | Keep the existing AST-to-C-to-host-compiler subset as an optional path; do not advertise interpreter timings as native code. |
| Rust runtime modules / FFI | Existing Rust VM is real, but no general native module loader has been added. |
| Specialized loops | No benchmark-specific specialization. Future general bytecode superinstructions need separate semantics tests. |

## Correctness and known limitations

New tests exercise synchronization on closure capture, recursion, local and
builtin shadowing, loop-returned closures, aliases, import invalidation, partial
error frames, serialized bytecode, C int64 precision, overflow promotion, negative
remainder/truncating division and unchanged RUNTIME002 diagnostics.

Differential tests explicitly preserve the existing Rust VM behavior rather than
assuming it equals the C interpreter. In particular, the pre-existing VM/compiler
module cases in `tests/runtime_perf_test.py` return null for some exported values;
that is documented/tested as a known limitation, not fixed or called correct.
Other known gaps include f64 conversions in Rust arithmetic/comparisons, broad
int64/overflow differences, closure semantics differences, potential retained
cycles and some compiler stack-growth behavior for declarations inside loops.
Benchmarks use bounded, nonnegative integers below those precision limits;
loop temporaries are assignments rather than repeated declarations. Do not make
the Rust VM the default backend based on these measurements.

No public C layout/ABI, language syntax, standard library API, native-package
format or bytecode serialization format is changed. The changes contain no
architecture-specific instructions. Linux x64 was tested locally; ARM64,
Windows and macOS require CI/real-target validation before release claims.

## Merge/release gate

See `benchmarks/results/TEST_RESULTS.md` and the generated reports. A known
baseline live HTTPS failure is not silently converted into a pass. Live
NxMirror/publishing tasks need credentials/network and are outside offline
runtime correctness tests. No package publication or npm release is performed
by this work. Merge/release should wait for maintainers to review the documented
limitations and platform CI results.

---

## v3.13 interpreter speed work (2026-12)

Scope: the public `mozhi` C++ tree-walking interpreter — the engine that
executes user scripts by default. The contributor-only Rust VM above is
unchanged by this work and remains non-default.

### Changes

1. `-O3 -flto` default build flags (was `-O2`; `make debug` unchanged).
2. Lexer ↔ environment name interning: identifier token literals are interned
   through the same table as environment entry names, so scope-chain lookups
   compare canonical pointers first and only fall back to strcmp for callers
   that pass non-interned names (`env_get`, `env_get_local`, `env_set`,
   `env_assign`, `env_update` in `interpreter/src/environment.cpp`).
3. Arch hot-path helpers in `interpreter/native/`: hand-written System V
   assembly for x86_64 and aarch64 plus a portable C fallback (identical
   symbols/contracts; `MOZHI_ASM=0` forces the C backend). The interpreter
   wires `fast_pow_ov` into the integer `**` fast path: exact int64
   exponentiation with overflow detection, replacing the previous libm
   `pow()` double call. Overflow, negative exponents and values outside the
   historical window still take the documented double path, so observable
   semantics are unchanged (verified for `2**63`, `(-2)**63 = INT64_MIN`,
   `(-2)**64`, `INT64_MIN**2/3`, negative/negative-odd, `0**0`).
   The simple arithmetic helpers are exported for tooling/benchmarks but are
   intentionally not substituted into the eval loop: an indirect call costs
   more than the compiler-inlined `lea`/`imul`.

### Measured result (local sandbox: Linux x86_64, GCC, median-of-7 verified)

| workload   | before (ms) | after (ms) | mz/py before | mz/py after |
| ---------- | ----------- | ---------- | ------------ | ----------- |
| int_arith  | 91.4        | 76.6       | 0.67         | 0.54        |
| float_arith| 106.0       | 87.0       | 0.71         | 0.57        |
| loop1m     | 87.2        | 76.4       | 0.72         | 0.59        |
| funcalls   | 40.7        | 36.8       | 0.91         | 0.84        |
| recursion  | 5.6         | 5.3        | 0.44         | 0.42        |
| arrays     | 19.6        | 17.5       | 0.60         | 0.47        |
| strings    | 13.2        | 13.1       | 0.83         | 0.81        |
| pow_int    | n/a (new)   | 4.8        | n/a          | 0.31        |

Observed on a 2-vCPU container; absolute numbers are environment-specific.
The guards in `tests/speed_regression_test.py` (ratio ≤ 1.25 and ≤ 300 ms
absolute) are relative/absolute regression tripwires, not performance
guarantees.

### Honest limits

- A tree-walking AST interpreter remains far from native-compiled speed;
  these changes close part of the interpreter-vs-CPython gap. The remaining
  structural costs are AST dispatch and per-value object churn; a bytecode
  VM or the native compiler path (`mozhi build`) is the route to
  C/Rust-level throughput for hot loops.
- The aarch64 assembly is validated by GNU as assembly, a real cross link of
  the harness, and disassembly review in this sandbox; real execution runs on
  the CI arm64 runner via `make test-fastops`.
- Local runs of `unified_build_test.py`/`native_build_test.py` fail where
  rustc is unavailable (pre-existing MOZHI_NATIVE=1 requirement); CI covers
  them.
