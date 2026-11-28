# Native 3.11 development architecture (experimental)

Status: implementation in progress, not a completed 3.11.0 release. The existing
3.10 interpreter, npm package and its language features remain unchanged.
The root Rust `mz` is an opt-in native development toolchain, not yet a replacement.

## Decisions and compatibility

The C interpreter and existing conformance tests are the behavior reference.
The old Rust VM is not: integer division and arithmetic above 2^53 differ.
Use independently typed, mutable local-slot MIR with explicit blocks/terminators.
This is non-SSA MIR: a forward must-initialization analysis is required at joins;
there are no implicit phi values. Types are Number (tagged i64/f64), Bool, String.
Number preserves exact integer arithmetic, overflow promotion, truncating integer
division, signed remainder, and explicit zero-divisor errors. Float remainder is
rejected in this experimental path rather than emulating unsafe legacy casts.
User functions initially accept/return Number. No closures, heap collections,
imports, globals captured by functions, or source annotations in this slice.
Unsupported constructs fail closed; they never disappear or invoke another engine.
No Node, shell, external compiler, package download, or bytecode fallback.

Backend comparison: Cranelift is the preferred candidate for a full optimizing
backend (Rust integration, AArch64/x64, register allocator); LLVM ORC brings broader
optimization/unwind tooling at substantial dependency/build cost. AsmJit introduces
C++/FFI and still requires frontend/runtime integration. Hand encoding has the
highest correctness burden. This first dependency-free baseline uses a deliberately
small stack-slot emitter: native control flow calls individual checked Rust numeric
intrinsics. It is not a performance backend, and must not be advertised as one.
The x64 backend now uses checked integer arithmetic/comparison fast paths with
float/overflow helper slow paths. Values still spill to stack between operations;
there is no register allocator. ARM retains the original helper baseline.
A backend interface separates encoding from verified MIR and runtime semantics.
No third-party backend has been adopted. Dependency acquisition is restricted in
this environment; all native-slice crates build offline without third-party crates.

Compiled function ABI (internal, experimental runtime ABI 1):
`extern C fn(context, arguments: *const Value, result: *mut Value) -> u64`.
Value is repr(C), 16 bytes: bits u64 then tag u64 (0=int,1=float,2=bool,3=string).
Strings are bounded immutable module-pool indices, not pointers. Zero status means
failure stored in the context; Rust panics must not unwind through generated frames.
All generated slots are stack roots (no managed heap/GC in this scalar slice).
Code is owned until Engine teardown; active calls borrow Engine via Arc. No eviction,
self-modification or unload while executing. A per-function OnceLock serializes
Uncompiled/Compiling/Ready/Failed publication; failed compilation is cached.
Recursion goes through the lazy dispatcher only after the caller is published.
Per-execution depth, block-fuel and output budgets, plus an engine code quota apply.
Emit RW, finalize RX, publish only finalized pointers. No RWX or dual alias mapping.
Linux x64 is locally tested; AArch64 requires native CI execution. Other OSes fail
clearly. No public/plugin ABI, dynamic native imports, GC, or language threads.

## MZX draft format 1.0 (experimental; not a stable released contract)

All integers are little endian, encoded individually, no native struct copies.
Header (48 bytes): magic `MZX\0`; major u16=1; minor u16=0;
header length u32=48; ABI u32=1; feature bits u32=0; section count u32=1;
directory offset u64=48; file length u64; CRC32 u32; reserved u32=0.
CRC32/ISO-HDLC covers the entire file with checksum bytes 40..44 treated as zero.
It detects corruption, NOT authenticity. Signatures/trust policy are not implemented;
local unsigned input is accepted but always verified. No encryption claims.
Directory entry (24 bytes): kind u32=1 (MIR module), flags u32=0,
offset u64=72, length u64=file length-72. No padding, overlap, duplicate,
unknown section, required feature, trailing byte or compression is accepted.
Payload: entry function u32; strings count u32 then length-prefixed UTF-8 strings;
function count u32, then each function: name string; parameter count u32;
slot count u32; one u8 type per slot (0 Number,1 Bool,2 String); block count u32;
blocks in ID order: instruction count u32; instructions; terminator.
Function result is Number; entry takes zero arguments. Symbols are non-executable
metadata; strings are literals, not original source. No source/debug section.
Instruction tags/operands are fixed in `compiler/mzx/src/lib.rs`; all slot, function,
string and branch references are u32. Constants store raw i64/f64 bits or canonical
bool. Calls carry function ID, destination, count and explicit argument slots.
Terminators: return slot, jump block, conditional (bool slot, yes block, no block).
No addresses, arbitrary imports, native library names or relocations are serialized.

Limits: MZX 16 MiB, source 1 MiB, tokens 8192, syntax/AST depth 64;
functions 256, slots/function 256, parameters 32, blocks/module 4096,
instructions/module 100000, string bytes/module 1 MiB, string/name 64 KiB.
Verifier checks all types, references, arities, terminators, reachable blocks and
must-initialized uses including loop/join dataflow. Validate before write and after
read. Execution never occurs during inspect/verify. Resource ceilings are part of
this experimental format profile. Changes require compatibility tests/version review.

## Threat model and release blockers

Untrusted source/MZX, codegen bugs, malformed control flow, resource exhaustion,
package tampering, filesystem races and unsafe FFI are trust boundaries. Bounds,
verification and quotas reduce risk; native JIT is NOT an OS security sandbox.
Run hostile inputs in an externally confined worker. Package signatures, provenance,
SBOM, license/vulnerability review, GC, complete language parity, unwind metadata,
AOT, production shared ABI and all-platform release validation remain blockers.
No normal execution network access or ambient module search is implemented.
No automatic updater or rollback trust claim. Do not publish 3.11.0 until the master
prompt's gates pass. Keep existing packages/features rather than silently breaking them.

## Scalar source grammar and diagnostics (current profile only)

This is a description of `compiler/frontend`, not a restriction on the complete
3.10 language. Whitespace/newlines are insignificant; semicolons are optional
between statements. `#` and `//` comments end at newline, no block comments.
Identifiers are ASCII `[A-Za-z_][A-Za-z0-9_]*`; UTF-8 is allowed in quoted literals.
Strings use either quote, with only `\n`, `\r`, `\t`, `\\`, `\"`, `\'` escapes.
There is no interpolation, hexadecimal/Unicode escape or source NUL support.
Decimal literals start with a digit, optionally followed by `.` and digits and/or
an `e`/`E` signed exponent. No hex, separators or nonfinite literals. Positive
integer literals must fit i64; `-9223372036854775808` is a special unary literal.
Runtime overflow can produce binary64 infinities/NaN, unlike source literals.

```text
program      := (function | statement | ";")* EOF
function     := "fn" identifier "(" parameters? ")" block
parameters   := identifier ("," identifier)*
block        := "{" (statement ";"? | ";")* "}"
statement    := ("let" | "const") identifier "=" expression
              | "return" expression
              | "if" expression block ("else" (block | if-statement))?
              | "while" expression block
              | "for" expression? ";" expression? ";" expression? block
              | "break" | "continue" | block | expression
primary      := integer | float | string | "true" | "false"
              | identifier | "(" expression ")"
call         := identifier "(" (expression ("," expression)*)? ")"
unary        := ("-" | "!" | "not") expression-at-unary-precedence
expression   := Pratt(primary, call, unary, binary-and-assignment-table)
```

Precedence low→high: assignment `= += -= *= /= %=`, `or ||`, `and &&`,
`== !=`, `< <= > >=`, `+ -`, `* / %`, unary, named call. Assignment is
right-associative and name-target-only; other binary operators left-associate.
Logical results are Bool via truthiness, with lazy RHS evaluation. No trailing
argument/parameter commas. Functions are top-level, hoisted for mutual recursion,
unique by name (no overloads), all Number parameters/results. All function paths
must explicitly return Number; entry may finish with implicit zero. Lowering uses
lexical local scopes and unique mutable slots; verifier rejects potentially
uninitialized reads at branch/loop joins. No implicit capture of entry locals.
A variable's static scalar type cannot change; Number's integer/float tag can.

Reserved names in declaration positions: `let const fn if else while return true
false null break continue and or for in`. Additional constructs are explicitly rejected
when encountered as statements/expressions. Intrinsic `echo`/`print` calls are
special-cased; this scalar profile is not a complete name-resolution contract.
`null` is reserved but unimplemented. No parser recovery: first error ends the
command. Syntax diagnostics currently include `SRC001` and byte offsets, semantic
lowering `SRC002`; **file/line/column spans and structured multi-error recovery
remain missing**, rather than being inferred from the existence of token offsets.
UTF-8-invalid CLI arguments exit 1 with a diagnostic instead of a Rust panic.

## Versions, cache and unresolved native metadata

The development compiler/package currently identify as `3.11.0`; MZX is draft
1.0 and runtime ABI is independently 1. There is no native standard library beyond
scalar intrinsics and no package dependency resolver in this slice. Separate
serialized language/compiler/stdlib compatibility declarations are **not yet in
the MZX payload**. Adding them requires an explicit draft format/golden migration;
ABI equality alone must not be treated as a future language compatibility policy.

The only code cache is per-process/per-Engine OnceLock ownership; no persistent
machine-code cache, deserialization of native addresses, cross-process cache,
network cache or cache-signing contract exists. Failed compilation is cached.
Code quota charges round conservatively to 64 KiB pages (not a 64 KiB per-function
code-size limit), defaults to 32 MiB, with 256 MiB hard maximum. Compilation
working buffers are separately bounded by verified MIR size but not by code quota.
Stats are snapshots: Ready/Failed derive from a published OnceLock result;
Compiling/Uncompiled can be momentarily stale during a concurrent snapshot.
No statistics field is used as an executable publication barrier.

There is no managed heap, GC stack map, registered generated-code unwind table,
DWARF/source map or safepoint polling beyond basic-block fuel checks. Runtime helper
panics are caught at ABI boundaries instead of unwinding through JIT frames;
allocation aborts/native signals are not recovered. Memory/thread/security tools
cannot instrument handwritten generated instructions merely by instrumenting the
Rust host. These limitations remain release blockers. See
[NATIVE_311_IMPLEMENTATION.md](NATIVE_311_IMPLEMENTATION.md) for the unsuppressed
local TSan failure and unexecuted instrumented-std/ARM CI gates.

C-style for has a loop-local initializer and explicit condition/body/increment/exit
MIR blocks. Continue targets increment; break targets exit. Omitted condition is
true; an explicit condition must be Bool in the typed native profile. For-in and
range values remain unsupported. Else-if chains count against parser statement
depth even without nested braces. See the offline control-flow manual for examples.
