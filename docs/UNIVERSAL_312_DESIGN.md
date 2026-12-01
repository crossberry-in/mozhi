# Mz Universal Build System — 3.12.0 engineering specification

## Status and authorization

The attached master specification is the target, not a description of an already
working universal product. The user's instruction to implement it in 3.12.0
supersedes the earlier 3.11.0 version freeze and authorizes source edits, not
commits, pushes, PRs, deployments or releases. Preserve the existing compiler,
JIT/runtime, old MZX data and uncommitted work. Do not introduce a different
language as the Mozhi execution engine.

**Implemented in this change:** phase-1 package core and CLI integration described
in [the exact wire specification](UNIVERSAL_312_FORMAT.md), legacy MIR compatibility,
scalar source execution, stdin, existing Linux host standalone reuse, and explicit
failure for unimplemented modes. [Results](UNIVERSAL_312_REPORT.md) distinguish
actual execution from proposed target support. Everything marked **proposed**
below is pending, not a public callable API.

## 1. Architecture and module responsibilities

```text
                       mz CLI / project coordinator
                                    |
         manifest validation -> dependency lock -> typed build graph
                                    |
                  +-----------------+--------------------+
                  |                 |                    |
           Mozhi frontend      foreign adapters    incremental cache
                  |          C/C++/Rust/Go/Zig/Python      |
           verified MIR          |            |          |
                  |         native objects  WASM/workers  |
                  +--------------+------------+----------+
                                 |
                      package index + integrity
                      /                       \
             MZX package writer        standalone bundler
                      |                       |
             MZX verified loader       platform executable
                      +----------+------------+
                                 |
              capabilities + dispatcher + lifetime manager
                  /              |                  \
          native Engine      WASM runtime       isolated worker
```

- **MZX Core:** typed headers/manifests/indexes, bounded reader, deterministic
  writer, integrity and compatibility verification. No implicit execution.
  Phase 1 lives in `compiler/mzx/src/package.rs` with SHA256 in `sha256.rs`.
- **Existing Mozhi frontend/MIR:** continue to parse/lower/verify Mozhi; do not
  replace the compiler with source interpretation. MIR 1.0 is an inner artifact.
- **Import resolver:** typed Mozhi/foreign edges, canonical project-relative
  resolution, explicit aliases, diagnostics with importer spans, graph cycles.
- **Export registry:** artifact-provided, schema-checked export descriptors;
  absence of a descriptor is not permission to invoke arbitrary symbols.
- **Adapters:** independent build graph nodes with declared toolchain/platform,
  input hashes, output descriptors and dependency lists. No adapter runs merely
  from inspecting a package.
- **ABI layer:** argument schemas, owned values/handles, dispatcher, conversion,
  bounded lifetime arenas and error bridge; independent of scalar runtime ABI 1.
- **Dependency manager:** lockfile, source integrity, transitive closure, licenses,
  target compatibility; language package tools remain behind adapter interfaces.
- **Build engines:** portable and native planning, not automatic source rewrites.
  Reject incompatible graph nodes before generating outputs.
- **Cache:** content-addressed immutable entries, concurrent writers and atomic
  publication. Never trust executable cache content based on path existence alone.
- **Runtime loader:** verify first, detect host ABI, choose a compatible artifact,
  acquire explicit capabilities, initialize once, execute, unwind/clean up.
- **Standalone bundler:** reuse audited format-specific executable generation;
  include runtime and explicitly redistributable dependencies; emit dependency
  report and licenses. An external compiler is a build-time requirement only.

All subsystems return structured diagnostics; the coordinator owns process exit
status. No dependency scanning should execute an untrusted library to inspect it.

## 2. Version and compatibility policy

Native development crates/workspace are 3.12.0. Package envelope is 2.0; legacy
MIR is still 1.0; scalar runtime ABI remains 1; standalone ELF container remains
v2. **Proposed `mz-abi-v1` is not the existing scalar runtime ABI.** Version each
contract separately, with explicit incompatibility diagnostics.

Keep default `mz build app.mz` as MIR 1.0 in this phase. Opt into the new envelope
with `--format mzx`. Both can be consumed by 3.12 `mz run app.mzx` or `mz app.mzx`.
3.11 rejects the new major safely. Preserve byte-for-byte golden MIR fixtures.
Earlier 3.10 full-language imports/web/package support must not be described as
implemented in the newer scalar frontend. Import compatibility needs actual
frontend/module execution work, not a parser spelling alias or legacy fallback.

Do not change published 3.11 artifacts in place. The installer still explicitly
supports 3.11.0; no automatic migration to experimental 3.12 is enabled. Existing
npm/NXC release scripts remain gated to their earlier releases. A 3.12 publication
pipeline requires separate tested authorization and metadata/version work.

## 3. Import system (proposed)

Preserve existing Mozhi import spellings where already implemented by the target
frontend, and add the master spec's explicit forms only with complete semantics:

```text
import "modules/helper.mz" as helper;
import foreign "native/math.c" as math;
import foreign "rust/fast.rs" as fast;
```

Parse imports to distinct AST node kinds; retain source path/span/alias. Resolve
Mozhi and foreign modules through separate registries. Package identifiers must
resolve through a lockfile, never concatenate into arbitrary filesystem paths.
Canonical paths must remain within declared module/dependency roots; detect
symlink escapes and case collisions before compilation. Reject duplicate aliases.

Build a dependency DAG with DFS color states and bounded node/edge/depth quotas.
Report cycles with the entire import chain. Initialization uses
Uninitialized/Initializing/Ready/Failed states, locks and a cached failure;
recursive initialization fails rather than deadlocking. Exactly-once applies
within a runtime instance, with explicit worker restart behavior. Import does
not imply trusted native execution or invoke a package build/install hook.

The current native scalar frontend still rejects imports. This change does not
make mznn or the master multi-language example run.

## 4. `mz-abi-v1` (proposed, separate from scalar Value)

Use a generated C-compatible wire contract shared by adapters, not Rust `Vec`,
C++ `std::string`, PyObject pointers, Go interfaces or language-specific structs.

Logical values: Null, Boolean, signed Integer64, Float64, String, Bytes, Array,
Map and Error. All composite/string/byte data are immutable owned values in a
bounded call arena, referenced by runtime-validated opaque numeric handles.
Maps have UTF-8 string keys, reject duplicates and preserve a specified order
(canonical serialization sorts keys). Preserve exact i64 values; do not coerce
all JSON/wire numbers through binary64. Define finite/nonfinite float policy
explicitly per transport; errors rather than lossy implicit conversions.

A proposed 16-byte descriptor is `{tag:u32, flags:u32, payload:u64}`; exact
alignment/layout will be frozen only after cross-platform ABI tests. Primitive
payloads hold bits; composites hold opaque handle IDs with generation counters.
A trusted native descriptor may contain function pointers **only at registration**,
never as serialized package data or language-value pointers. Validate handles,
argument counts and declared signatures before invocation.

Host table: version/size negotiation, arena allocation/copy, retain/release,
array/map iteration, error construction and cancellation checks. Registration
returns bounded export name/signature/capability/transport descriptors. Invocation
returns success plus a value, or a structured error; never throw/panic across the
boundary. Caller owns the call arena and drops it after explicitly copying any
returned persistent value. Foreign modules must not free host memory or retain
borrowed call references. Handle quotas, recursion and total encoded bytes apply
across nested calls. Cyclic graphs are rejected in v1 transfers.

Errors carry stable code, module/function identity and bounded redacted message.
Never dump env, command lines with secrets, tokens or raw remote response bodies.
Catch native wrapper exceptions/panics before returning. A native segmentation
fault is not recoverable by try/catch: use a worker for crash isolation.

### Transports

1. **In process:** trusted compatible C ABI wrapper only. Not a sandbox; full
   process privileges. Validate OS/CPU/libc/ABI and dependency closure first.
2. **WASM:** handle/copy bridge through linear memory, checked ranges, explicit
   imports, guest memory/table/fuel quotas; no native pointer sharing.
3. **Worker:** length-framed versioned binary messages, request IDs and bounded
   sizes/depth, explicit startup/ready/shutdown, deadline/cancellation and handle
   reclamation. No pickle, eval, shell command strings or unauthenticated sockets.
4. **RPC:** worker schema over an authenticated transport, peer identity, quotas,
   replay/request matching, failure/cancellation semantics and secret redaction.
   Disabled by default; not needed for initial local adapters.

## 5. Independent language adapters (proposed)

| Adapter | Explicit export/build contract | Runtime/portability concerns |
| --- | --- | --- |
| C | `mz_foreign.h` wrappers, MZ_EXPORT descriptors; declared headers/compiler/link flags; no arbitrary symbol discovery | C ABI, libc/system dependencies, undefined behavior; WASM only with compatible imports |
| C++ | `extern "C"` generated wrappers; catch all exceptions and convert errors | Never expose STL layout; matching standard library dependencies; RTTI/exceptions remain internal |
| Rust | `#[mz_export]` proc macro or generated wrappers; pinned Cargo.lock; cdylib/staticlib or WASM | `catch_unwind` where supported, no Rust ABI crossing; panic=abort requires worker or explicit trust; build.rs executes at build time under policy |
| Go | generated C ABI wrappers with runtime-owned handles or worker; pinned go.mod/go.sum | CGO/toolchain requirements explicit; no Go heap pointer leakage; multiple Go runtime embedding needs research; prefer worker initially |
| Zig | declared `export` C ABI wrappers and descriptors, explicit target/libc/build.zig inputs | Zig version/build APIs pinned; WASM imports explicitly checked; arbitrary build.zig is build-time code |
| Python | explicit decorator/export manifest, embedded CPython in isolated worker initially | Pin interpreter/stdlib/wheel ABI; never use system Python as a hidden fallback; interpreter/GIL/init/shutdown and extension compatibility are versioned |

Adapters report dependencies, license notices, toolchain identity and every
export signature to the build graph. Tool invocation uses argv arrays, fixed
working directory, sanitized environment, stdout/stderr size caps and deadlines.
No shell interpolation or implicit network downloads. Toolchain discovery is
build-host behavior; target machines run bundled artifacts without compilers.

CPython bundling must include redistributable interpreter, needed stdlib, wheels
and transitive dependencies, resources and native extension libraries. Scan
wheel tags/OS/CPU/Python ABI/glibc; reject incompatible wheels. NumPy/BLAS, GPU
runtimes and platform frameworks are not automatically portable or legally
redistributable. Record host drivers/services rather than pretending to bundle
them. The decorated Python example needs a real `mz_foreign` bridge package,
not just copied source. This is not implemented in phase 1.

## 6. Build engines, targets and dependency planning (proposed)

Canonical logical targets from the master spec map to compiler triples plus
ABI metadata, not just architecture strings:

| Logical target | Required validation |
| --- | --- |
| `aarch64-linux` | ELF64 AArch64, glibc/musl distinction, minimum libc/OS, CPU features |
| `x86_64-linux` | ELF64 x86-64, libc, instruction set baseline |
| `x86_64-windows` | PE/COFF x64, Windows SDK/runtime/minimum version |
| `aarch64-macos` | Mach-O ARM64, deployment target, SDK, code-signing policy |
| `x86_64-macos` | Mach-O x86-64, deployment target, SDK, dependencies/signatures |

**Current execution implementation remains Linux x64/ARM64 JIT only.** No
Windows/macOS artifact is generated here. Cross-building is not execution proof.

Portable planning compiles supported foreign modules to a frozen WASM/WASI
profile (proposal: WASI preview1 first; component-model evaluation separately).
Pin WASM engine/version/allowed imports, preopen directories, clocks/random,
network and worker hooks. Include its runtime in supported Mozhi distributions.
Use guest fuel plus wall deadlines and memory limits; JIT fuel alone does not
bound blocking I/O. Unsupported syscalls, threads, native CPython extensions or
GPU libraries make the graph nonportable and produce module-specific errors.
Do not silently replace them with native artifacts under a portable-only request.
Phase-1 `portable` packages contain architecture-independent MIR, **not WASM**.

Native planning builds each target's graph separately, verifies ELF/PE/Mach-O
machine, dependency ABI and minimum OS/libc before packaging. Analyze dependencies
statically with format parsers rather than running `ldd` on untrusted binaries.
Bundle only legal, compatible redistributable libraries; record unavoidable
system loader/libc/framework/driver/service requirements. Linking and dependency
scanning are not yet generalized beyond the existing host ELF standalone.

Dependency records need name, version, immutable source, SHA256, license/SPDX,
language, target predicate, transitive required libraries, build options and
resolved compiler/runtime identity. Proposed `mz.lock` is deterministic canonical
UTF-8 with schema version, graph IDs and per-target resolved closure. Source
archives reject traversal/symlinks, duplicate names and decompression bombs.
Do not run resolver/install hooks during execution. Offline mode fails on a
cache miss; it does not silently access a registry.

## 7. Project manifest (proposed full schema; implemented subset below)

Full `mz.toml` tables from the attachment:

- `[project]`: required name/version/entry, optional description/license; entry
  project-relative and normalized. Reject empty/NUL strings and unsafe roots.
- `[build]`: format `mzx|bin|all`, mode `portable|native|both`, optimization
  `debug|release`, optional output/output_dir, incremental Boolean.
- `[targets]`: portable Boolean and unique list of native logical target IDs.
- `[languages]`: booleans for mozhi/c/cpp/python/rust/go/zig, disabled by default
  except Mozhi; activation does not grant runtime capabilities.
- `[foreign]`: ABI `mz-abi-v1`, default transport, explicit trusted module list;
  per-module overrides must not elevate global trust silently.
- `[dependencies]`: typed language package declarations, resolved through lockfile;
  duplicate names/constraints, unknown keys and unpinned release builds fail.
- Proposed `[permissions]`: allowed runtime filesystem roots, network destinations,
  process permission, deadlines/memory/output quotas. Packaging records requested
  capabilities; the runtime host grants them independently.

Parse all schema/target/transport conflicts before invoking any compiler. Use a
proper bounded TOML parser before claiming support for the full example. The
**implemented phase-1 parser remains the existing strict scalar subset**:
`[project] name/version/description/license/entry`, `[build] mode=mzx|standalone`,
output and opt_level=0|1. It now accepts the filename `mz.toml` or legacy
`mozhi.toml`, but rejects their simultaneous presence. New build modes/formats are
CLI-only for now. Unknown full-schema tables fail, never silently disappear.
Explicit CLI source input still bypasses config. No `mz.lock` resolver yet.

## 8. Package format and future expansion

The implemented custom non-ZIP format is fully specified in
[UNIVERSAL_312_FORMAT.md](UNIVERSAL_312_FORMAT.md). It has a versioned header,
bounded canonical manifest, single target/profile index, artifact and whole-file
SHA256, and a verified inner MIR 1.0. No compression/signatures/foreign payloads.

**Proposed future format:** versioned canonical manifest with module IDs,
export/signature descriptors, dependency closure, runtime/WASM/ABI ranges,
capabilities and licenses; sorted indexed payloads for MOZHI/PORTABLE/NATIVE/
LIBRARIES/SYMBOLS/SECURITY. Define exact schema and record layout in a new
revision before allowing multiple artifacts. Index entries require kind, target,
compression, compressed/uncompressed lengths, absolute range and digest. Verify
all bounds/overlaps/duplicates before decompression. Cap total expansion, ratio,
record count and individual payload size. No executable hooks in metadata.

Optional signatures require a specified algorithm (proposal: Ed25519), key IDs,
canonical coverage, trust roots, revocation and strict verification policy.
Include all security-relevant metadata/digests, not only program bytes. Reject
required signatures when trust cannot be established. A SHA256 checksum is not
a signature. Encryption, if ever added, does not replace authenticity.

## 9. Runtime loading and trust (proposed multi-artifact behavior)

```text
bounded read -> version/ABI -> integrity/signatures -> manifest/graph validation
 -> host OS/CPU/libc detection -> matching artifact -> capabilities/trust decision
 -> initialization once -> bounded ABI invocation -> cleanup/shutdown
```

Exact OS/CPU is insufficient for compatibility: check libc, CPU features, minimum
OS, required runtime/ABI and dependencies. Deterministic selection picks the best
compatible declared native artifact, otherwise a supported portable artifact if
policy/mode allows it. Never execute the wrong machine code or silently install
a runtime from the network. No artifact -> descriptive incompatibility error
listing failed predicates. No compatible WASM engine -> error, not source eval.

Native module loading is disabled without explicit trust; it cannot be sandboxed
by an ABI type checker. Worker/WASM restrictions are separate. Resolve libraries
only from verified package roots or explicitly approved system locations; avoid
cwd/environment DLL search hijacking. Reject arbitrary native initializer side
effects during inspection. Treat library constructors as code execution.

## 10. Standalone output

**Implemented:** existing host Linux ELF standalone can be built with legacy
`--standalone` or `--format bin --mode native`. It embeds verified scalar MIR
and the runtime/JIT and executes without source or separate Mozhi/toolchains.
It remains lazy JIT, **not AOT**, and needs normal Linux dynamic loader/libraries
and JIT permissions. Inspect/verify now validate a marked ELF's embedded MIR
without executing it; this does not certify every ELF code byte or dependency.

**Proposed general bundler:** target-specific ELF/PE/Mach-O executable writers,
foreign object/link/runtime integration, dependency scanner, license bundle,
loader search hardening and manifests for system requirements. Pin linkers/SDKs;
keep PIE/RELRO/DEP/ASLR/W^X/code-signing protections. Windows/macOS support needs
platform-specific code memory and unwind/FFI implementation, not an extension
rename. Direct `./app` and `app.exe` execute their embedded entry, not the CLI.

If Python is present, bundle its worker executable/runtime/dependencies too;
one executable may need a verified resource layout or secure private extraction.
Specify extraction directory ownership, symlink/hardlink rejection, atomic writes,
hash checks and cleanup before claiming a one-file distribution. Never write
untrusted executable bytes into a shared predictable temp path. Some dependencies
remain unbundleable. Test with no Mozhi/toolchain/Python installation and record
system libraries still required. "Standalone" is target-specific, not universal.

## 11. CLI contract

**Implemented now:**

```sh
mz --version                         # 3.12.0 development
mz run app.mz
mz - < app.mz
mz build app.mz                      # legacy MIR 1.0
mz build app.mz --format mzx --mode portable -o app.mzx
mz app.mzx                          # accepts legacy MIR too
mz run app.mzx
mz inspect app.mzx
mz verify app.mzx
mz build app.mzx --format bin --mode native -o app
./app
mz inspect app                       # marked ELF only, non-executing
mz verify app
mz help universal
```

`--format mzx` defaults mode to portable; `--format bin` defaults native. CLI
input must precede options, or omit input to use the project entry. Explicit
output paths use the existing atomic safe writer; stdin build requires -o.
Default output naming remains `<input>.mzx` / `<input>.native` in this phase,
not the proposed complete `build/` tree. Modes/targets/duplicates are validated
before consuming stdin or writing output. `--json` precedes commands.

**Not implemented:** `init`, `pkg install`, `test` for adapters, `doctor`, `clean`,
incremental/rebuild flags, format all, mode both, native-package artifact selection,
--target, and manifest full-schema planning. These fail rather than create
placeholder outputs. An unknown/non-build flag is an error. No foreign imports
are accepted by this phase's scalar compiler.

**Proposed completed behavior:** `--format all --mode both --target all` creates
`build/app.mzx` plus only validated target executables under `build/native/`.
Builds never claim a target if its compiler/SDK/dependencies or execution gate
are unavailable. Stage all outputs and publish an output manifest after success;
failed builds preserve prior valid artifacts. Define multi-output transaction
recovery before implementing all. Structured diagnostics should include command,
module, target, phase, code and bounded redacted message; avoid unstable free-form
output parsing. Existing successful exit 0 and failure 1 remain compatible.

## 12. Incremental cache (proposed)

`.mzcache/{mozhi,c,cpp,python,rust,go,zig,wasm,native,linker,package}/` stores
content-addressed immutable records. Keys hash source bytes, compiler binary/
version, flags, target OS/CPU/libc, lockfile closure, environment allowlist, ABI,
Mozhi/runtime versions, manifest config, build scripts and generated headers.
Include transitive inputs and toolchain identity; mtimes alone are not valid.

Verify cached metadata/output hashes before reuse. Reject partial records;
create privately, sync and atomically rename with locking. Distinct untrusted
projects must not poison a shared executable cache. `clean` must only remove
owned cache roots, never follow attacker paths. No cache implementation is added
by this phase, so repeated builds recompile safely.

## 13. Security and resource model

- Verify bounded metadata and payloads before execution. SHA256 gives integrity,
  not trust; native code needs a host trust decision even when signed.
- Never execute downloaded code or install scripts automatically. Build tools,
  Cargo build.rs, Python install hooks and Zig build scripts are code too.
- Separate build-time network/process permissions from target runtime permissions.
- Native modules share process permissions; use isolation for untrusted modules.
- WASM memory/fuel/import limits, worker OS limits and host-operation deadlines
  are required. Fuel cannot interrupt a blocking syscall or malicious native C.
- Per-call byte/depth/handle limits, process output caps and bounded cleanup.
- Preserve existing JIT RW->RX publication, icache synchronization, arithmetic
  semantics and per-block fuel accounting. Never trade these for benchmark wins.
- Redact secrets in URLs, headers, argv/env and exception messages. No token
  embedding, credential fallback or signature-verification bypass switch.
- Dependency licenses/SBOM list actual redistributable runtime components, not
  a claim to detect every system/optional transitive dependency.

## 14. Testing and rollout

Each phase requires a native executed fixture, failure tests and unchanged legacy
MIR/source behavior. Test aliases/cycles/missing exports, ABI types/ownership/
large transfers, compiler failure preservation, cache invalidation/reproducibility,
malformed package headers/ranges/digests/metadata, dependency ABI conflicts,
shutdown, OS permissions, quotas, unsigned/native trust denial and corruption.
Fuzz container/MIR parsers without executing mutated artifacts. Test signatures
with fixed independent vectors; never invent passing tests for unavailable APIs.

Target gates: execute packages and standalone on native Linux ARM64/x64,
Windows x64 and macOS ARM64/x64 or a documented validated target environment.
Cross-build/emulation/hardware are separate evidence categories. Test without
host language toolchains and with controlled loader paths. Record dependency
requirements and licensing for each output. Keep sanitizer/leak/race testing and
independent C ABI clients. Python native extensions and multiple Go runtimes need
separate compatibility experiments. None of those completed-platform claims is
made by phase 1.

## 15. Ordered remaining roadmap

1. **Package core:** implemented bounded phase-1 envelope + MIR packaging;
   extensible multi-module manifest/signatures/compression still pending.
2. **Foreign ABI:** owned dynamic values, safe conversions/handles, export registry,
   dispatcher/error/lifetime tests. Dynamic Mozhi language/module foundation is
   a prerequisite for the example, not skipped by a packaging feature.
3. **Native adapters:** first one working C wrapper end-to-end, then C++, Rust,
   Go, Zig independently, preserving runtime boundaries and trust policy.
4. **Python runtime:** embedded isolated CPython, explicit exports, locked/bundled
   stdlib/packages/native extension closure and no-system-Python execution test.
5. **Portable engine:** vetted WASM/WASI runtime and import/capability/ABI policy;
   real module execution before claiming portable foreign calls.
6. **Multi-target native builds:** SDKs/linkers/dependency scans and actual target
   tests. Do not fabricate native artifacts from a host-only binary.
7. **Loader:** verified selection/fallback/init/shutdown, once-only registry,
   capabilities and dependency handling.
8. **Standalone:** generalized linker/resource/runtime bundler, ELF/PE/Mach-O,
   dependency and signing validation; no-toolchain target tests.
9. **Production:** hardening, SBOM/licenses, reproducibility/cache security,
   performance, full docs and release gates. Only then call the complete master
   acceptance criteria satisfied.

The final objective remains one project -> one multi-artifact MZX package +
target-specific standalone binaries. Phase-1 packaging alone does not deliver
the complete seven-language or five-platform product.
