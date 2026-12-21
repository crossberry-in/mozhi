# SHF — Self-Hosting Frontend (Mozhi-implemented compiler core)

Mozhi-core compiler components written in Mozhi (`.mz`) itself, per
`docs/SELFHOST_POLICY.md` §1. This package is the seed of the 100%-Mozhi
compiler: it must never be reimplemented in Rust/C/C++.

## Components

| Stage | File | Status |
|---|---|---|
| 1. Lexer | `lexer.mz` | **complete (stage 3: production token set, UTF-8-safe)** |
| 2. Parser + AST | `parser.mz` | **complete (stage 3: full production grammar incl. match + rest params; stage 4 additive annotation/lexeme capture, int64-exact integers, SHP009)** |
| 3. Semantic / types | `semantic.mz` | **complete (stage 4: symbol table, scopes, SHS001–012, conservative type lattice, annotation contracts)** |
| 4. MIR lowering | `mir.mz` | **complete (stage 4: scalar-profile lowering, interchange v1 writer, IEEE-754 bit derivation)** |
| 5. MIR verification | `mir_check.mz` | **complete (stage 4: budgets, slot typing, reachability, must-init)** |
| 6. Optimizer | `opt.mz` + `opt_copy_prop.mz` | **complete (stage 5: O0–O3 dispatcher reusing the backend passes through the `mir_model`/`util` adapter shims; copy propagation is new; verify-after-every-pass with rollback)** |
| 7. Reference evaluator | `mir_interp.mz` | **complete (stage 5: executes interchange-shaped modules; powers the optimizer equivalence proof)** |
| 8. MZ-Safe Phase 1 | `mir_safety.mz` | **complete (stage 5: ownership verifier port — v2 documents verified, MZS001/002/005/008, drop elaboration; differential-tested against the Rust oracle)** |
| 9. Compiler driver | `driver.mz` + `mzc.mz` | **complete (stage 5: `check`/`build`/`export`/`verify` CLI behind the mz contract, structured diagnostics, exit codes)** |

Stage reports: `docs/SELFHOST_STAGE3.md`, `docs/SELFHOST_STAGE4.md`.

## Lexer (`lexer.mz`)

`lx_lex(src)` returns `[tokens, errors]`.

- Token records: `[type, value, line, col]`; type is one of `"keyword"`,
  `"ident"`, `"int"`, `"float"`, `"string"`, `"op"`, `"newline"`, `"eof"`.
  Token lists always end with a single `"eof"` record.
- Error records: `[code, message, line, col]`; lexing recovers and continues.
- Diagnostics: `SHX001` unexpected character, `SHX002` unterminated string
  literal, `SHX003` unterminated block comment, `SHX004` unknown string
  escape (recovered verbatim).
- Semantics follow the production language: `#` and `//` line comments,
  nested `/* /* */ */` block comments, significant newlines (runs collapsed),
  `**` power, `?.` / `??`, compound assignments, `=>` (fat arrow), `...`
  (rest parameter; bare `..` is `SHX001`), the production keyword set
  (`const`, `pub`/`public`/`private` included) and reserved-inert keywords
  (`struct enum trait impl try catch defer throw async await`).
- UTF-8: multi-byte sequences are preserved verbatim inside string literals
  (byte-oriented columns, matching the production lexer); non-ASCII bytes
  outside strings/comments are one `SHX001` per byte.

## Parser (`parser.mz`)

`pa_parse(toks)` returns `[program, errors]` where `program` is an AST of
maps `{"type", "line", "col", ...}` mirroring the production interpreter's
`NODE_*` structs, and `errors` are `[code, message, line, col]` records.

- Full production grammar: Pratt expressions with the production precedence
  ladder; statements `let`/`const`, `fn` (incl. `...rest` parameters,
  `: type` annotations and `= default` values), `if`/`else`/`else if`,
  `while`, C-style `for`, `for-in`, `return`/`break`/`continue`, `import`
  (module, dotted, alias, `alias from "pkg"`, language imports),
  `from <pkg> import ...`, `pub`/`public`/`private`, reserved-inert
  `struct enum trait impl try defer`, and `match` (`pattern => body` arms
  with `_ =>` default; block or expression bodies).
- Diagnostics: `SHP001` unexpected token, `SHP002` unbalanced delimiter
  (names the opener), `SHP003` invalid expression start, `SHP004` unexpected
  end of input, `SHP005` rest parameter must be last, `SHP006` only one rest
  parameter, `SHP007` required parameter after defaulted parameter, `SHP008`
  missing `=>` in match arm, `SHP009` integer literal out of the signed
  64-bit range (stage 4, production strtoll/ERANGE wording). Messages mirror
  the production parser's.
- Stage 4 additive AST fields (production drops the same information;
  consumption unchanged): `integer.raw` (exact lexeme), `const.decl_kw`
  (`let` vs `const`), `const.type_ann`, `func`/`function.param_types`,
  `func`/`function.ret_ann`. Integer `value`s are int64-exact (the
  interpreter's `int()` builtin truncates through a 32-bit atoi).
- Newline-aware where production is newline-blind; every program the
  production parser accepts parses here with the same first-error class on
  malformed input. Intentional divergences are documented in
  `docs/SELFHOST_STAGE3.md` §3 (exponent float literals are accepted by the
  SHF lexer; the C++ interpreter's lexer splits them — inherited stage 3
  divergence, matching the Rust scalar toolchain).

## Semantic analyzer (`semantic.mz`)

`se_check(prog)` returns `{ok, errors, warnings, funcs, fnorder, fnodes,
stats}`; `se_check_with(prog, extern)` additionally resolves corpus-wide
external symbols (modeling the interpreter's direct binding of plain-import
functions). Diagnostics are `[code, message, line, col]` records; `ok` is
false only when at least one error was emitted.

- Scope model mirrors the runtime: functions and `for`/`for-in` loops
  introduce scopes; plain blocks, `if`/`while` bodies and match arms do not;
  plain assignment creates bindings; reads and compound assignments require
  them; the collection pass pre-binds top-level names so forward references
  and recursion resolve.
- Errors: `SHS001` undefined variable, `SHS004` unknown function, `SHS005`
  not-a-function, `SHS006` arity (RUNTIME010 wording), `SHS008` return
  outside function, `SHS009` break/continue outside loop, `SHS010` type
  mismatch (RUNTIME001 wording; declared `: type` / `-> type` contracts).
- Warnings (runtime-permitted): `SHS002` duplicate declaration, `SHS003`
  assignment to constant, `SHS007` duplicate parameter, `SHS011` variable
  changes type, `SHS012` argument/annotation mismatch.

## MIR lowering (`mir.mz`) and verification (`mir_check.mz`)

`ml_lower(prog, sem)` returns `{ok, errors, module}`; `ml_to_interchange`
writes interchange v1 JSON (byte-identical to the production writer);
`ml_f64_bits` derives IEEE-754 bit patterns; `mc_module` structurally
verifies a module (budgets, slot typing, edges, reachability, must-init).
The scalar profile mirrors the production scalar frontend: literals, let/
const, plain and compound assignment, arithmetic/comparisons, `and`/`or`,
if/else, while, C-style for, break/continue, return, calls (user functions
and echo/print), strings — everything else is SHM001. Functions do not see
entry-level variables (no globals/closures in interchange MIR); every
non-entry function must return on every path; the entry function gets an
implicit `return 0`.

## Running the tests

```sh
cd selfhost/frontend
../../interpreter/build/mozhi lexer_test.mz
../../interpreter/build/mozhi parser_test.mz
../../interpreter/build/mozhi semantic_test.mz
../../interpreter/build/mozhi mir_test.mz
../../interpreter/build/mozhi parity_test.mz               # frozen interchange vs `mz export`
../../interpreter/build/mozhi corpus_semantic_test.mz      # 39 corpus files, zero errors
../../interpreter/build/mozhi corpus_lower_test.mz         # 27 native files, structured SHM
../../interpreter/build/mozhi native_parse_test.mz         # differential vs production: native/*.mz
../../interpreter/build/mozhi selfhost_parse_test.mz       # differential vs production: std/*
../../interpreter/build/mozhi selfhost_dogfood_test.mz lexparse
../../interpreter/build/mozhi selfhost_dogfood_test.mz semir
../../interpreter/build/mozhi selfhost_dogfood_test.mz t1
../../interpreter/build/mozhi selfhost_dogfood_test.mz t2
../../interpreter/build/mozhi selfhost_dogfood_test.mz s5
../../interpreter/build/mozhi opt_adapters_test.mz         # backend passes reused through the adapter shims
../../interpreter/build/mozhi opt_test.mz                  # copy propagation + O0-O3 dispatcher
../../interpreter/build/mozhi opt_equiv_test.mz            # optimizer semantic equivalence (O0 == O1 == O2 == O3)
../../interpreter/build/mozhi driver_test.mz               # compiler driver + artifact round trips
../../interpreter/build/mozhi safe_test.mz                 # MZ-Safe Phase 1 vs the frozen Rust oracle verdicts
../../interpreter/build/mozhi selfhost_pipeline_test.mz    # end-to-end: file -> artifact -> verify -> execute
# -> ...: all assertions passed
```

The self-hosted CLI (stage 5):

```sh
../../interpreter/build/mozhi mzc.mz check  parity/p01_arith.mz
../../interpreter/build/mozhi mzc.mz build  parity/p01_arith.mz -O2 -o /tmp/p01.mir.json
../../interpreter/build/mozhi mzc.mz export parity/p01_arith.mz
../../interpreter/build/mozhi mzc.mz verify /tmp/p01.mir.json
# exit codes: 0 success, 1 diagnostics (CLI001), 2 misuse (CLI003)
```

The live MZ-Safe differential (Rust oracle vs the Mozhi port; needs cargo):

```sh
python3 tools/run_safety_differential.py   # offline cargo build; verdicts are diffed line-by-line
```

The differential harnesses compare the SHF parse inventory against
`native_inventory.mz`, a frozen snapshot produced by the **production C++
parser** (regenerated with the local `scripts/prod_dump.cpp` oracle built
from the interpreter objects). The parity oracle documents come from the
production Rust compiler (`mz export`) and are frozen. The dogfood test
runs in four interpreter invocations because the interpreter does not free
per-file ASTs until exit and the package has outgrown one process's memory
budget. `parser.mz`, `semantic.mz` and `mir.mz` parsing themselves with
zero errors are the self-hosting milestone checks.

## Stage 5 notes

- **Adapter shims** (`mir_model.mz`, `util.mz`): plain imports resolve
  against the process CWD (probe-verified), so the backend passes are
  loaded through these two files, which forward every call to the real
  `native/` modules via script-dir-relative file-path imports. The
  optimization algorithms stay single-sourced in `native/`.
- **`opt_dead_code.mz` bug fixed (stage 5):** terminator reads were
  collected inside the per-instruction loop, so values whose only uses
  were empty blocks' return/branch terminators were deleted as dead. The
  backend selftest and the stage 5 equivalence tests cover the fix.
- **`ml_f64_bits` int-input bug fixed (stage 5):** the normalization loop
  used the substrate's integer division for int inputs; float literals
  were unaffected (which is why the frozen interchange parity passed).
- The frozen inventory (`native_inventory.mz`) was regenerated with the
  production-parse oracle so the stage 5 files are covered by the same
  production-parse differential as stages 1-4 (70 files, 639 functions;
  stage 6 regenerated it again: 76 files, 683 functions, now covering
  `region.mz`/`loan.mz`/`borrow_check.mz`).

## Stage 6 components (MZ-Safe Phase 2)

- **`region.mz`** (`rg_`): region tags, the `MAX_REGIONS=1024` budget and
  `Ref:<Shared|Mut>:<scalar>` tag parsing (region identification and
  containment). Region tags name borrows; lifetimes are derived.
- **`loan.mz`** (`ln_`): the two loan dataflows — forward-must **validity**
  (entry empty, intersecting joins: a loan is usable from birth to
  `end_borrow`) and backward-may **conflict relevance** (NLL intervals from
  birth to last use or explicit end; union joins) — plus the static
  per-slot loan registry and per-instruction relevance snapshots.
- **`borrow_check.mz`** (`bc_`): the walk-with-checks — conflicts
  (MZS003), owner destruction while borrowed (MZS004), expiration
  (MZS005), owner-initialization borrow forms reusing the Phase 1 fact
  sets (MZS001/002/005).
- **`mir_safety.mz`** extensions: `Ref` type tags, the four loan opcodes in
  the typing table, ref-handle misuse diagnostics, one-borrow-per-ref-slot,
  region budget, term-level escape checks, and the orchestration
  (ownership pass first, loan pass second, first violation wins).
- **`borrow_test.mz`**: NLL matrix, boundary escapes, malformed MIR,
  200-loan stress, 300-block CFG loan liveness, fail-closed gates.
- The frozen differential is 34 documents (`parity/safety/`,
  s16-s34 are the loan corpus); `expected.txt` is captured from the Rust
  oracle and the Mozhi port reproduces every verdict byte-for-byte
  (11 accepts, 23 rejections). The live differential
  (`tools/run_safety_differential.py`) executes both verifiers.

## Stage 7 components (SHF stage 7, branch `feat/selfhost-mz-stage7`)

- **Interchange v2 writer + reader** (`mir.mz`): `ml_to_interchange`
  writes version 2 for memory-bearing modules with the exact Rust field
  order (scalar modules stay byte-identical v1); unknown opcodes are
  refused explicitly, never silently serialized. `ml_from_interchange`
  validates v1+v2 documents explicitly (versions, slot tags, opcodes,
  field presence/types/bounds) and rebuilds the in-memory module map —
  38 of the 41 frozen safety documents round-trip byte-identically (the
  three parse-level rejects are pinned as reader rejections).
- **Structural v2 verification** (`mir_check.mz`): per-version slot-tag
  validation, memory-opcode typing mirroring the Rust table, the region
  budget; the driver's verify path runs structural + full MZ-Safe
  verification on v2 documents and reports MZS-coded diagnostics.
- **Borrow source syntax** (`mir.mz` lowering + `semantic.mz`): the
  MZ-Safe intrinsics `alloc_owned("T")`, `move_from`, `drop_owned`,
  `borrow_shared`/`borrow_mut` (fresh per-function region ids),
  `read_ref`, `end_borrow` parse as ordinary calls and lower to the
  memory opcodes; SHM011 covers intrinsic misuse.
- **Runtime ownership validation** (`mir_interp.mz`): the reference
  evaluator executes the memory profile — owned/moved/dropped/ref/uninit
  tagging; use-of-moved, double drop, use-after-drop, copy of an
  Owned/Ref value, expired borrows and double end are trapped with the
  verifier's MZS-coded located diagnostics.
- **Whole-program imports** (`modload.mz` + `driver.mz`
  `drv_compile_file`): resolution order mirrors the runtime; the merge
  is depth-first in declaration order, cycle-safe, with
  last-definition-wins shadowing. Every core module now merges its
  closure and passes semantic (driver.mz: 20 modules, 385 statements,
  23 shim/native shadowings) and stops only at the aggregate profile.
- **Loop-precision corpus** (`parity/safety/` s35-s41): fresh-loan-per-
  iteration, loop-carried, nested-loop and multi-exit shapes accepted;
  back-edge ends, post-loop uses and join conflicts rejected — 41/41
  byte-identical verdicts on both verifiers, live differential.

## Running the stage 7 tests

```sh
../../interpreter/build/mozhi v2_test.mz           # v2 writer/reader + structural v2 + driver verify
../../interpreter/build/mozhi borrow_src_test.mz   # borrow source syntax end to end + runtime traps
../../interpreter/build/mozhi import_test.mz       # whole-program module loading
../../interpreter/build/mozhi borrow_test.mz       # incl. the s35-s41 loop matrix + 50-loop convergence
python3 tools/run_safety_differential.py           # 41/41 live differential (needs cargo)
```

The bootstrap Rust-independence proof (no staticlib): build with
`MOZHI_NATIVE=0` (the Makefile's source-only configuration) and run the
whole suite on that binary — all 19 suites and 5 dogfood parts pass; the
native-build CLI degrades to an explicit compile-time refusal.
`scripts/stage7_bootstrap_proof.sh` runs the proof end to end.

## Next stages (in order)

1. Aggregate MIR profile (the exact remaining blocker for compiling the
   frontend with itself): mixed-content containers force a dynamically
   typed `Value` domain with runtime-dispatched ops, string coercion and
   Value-tolerant comparisons — a Phase 4+ backend project per
   `docs/MZ_SAFE.md`; the audited per-module surface is in
   `docs/SHF_STAGE7_AUDIT.md` §3.5.
2. Owned runtime in the Rust engine (Phase 3): heap model for the JIT
   (checked allocator, drop glue, generation handles); the reference
   evaluator already validates runtime ownership.
3. Declared region scopes and outlives constraints (Phase 3+).
4. Cross-function loans behind reference-typed call signatures (Phase 3+).
