# SHF Stage 4 — Mozhi-Native Semantic Analysis and MIR Lowering

Status: **complete**. Branch `feat/selfhost-mz-frontend`, four commits on top
of the stage 3 tip (`191318e`), base `96be1c1` (origin/main). All
implementation is Mozhi (`.mz`) per `docs/SELFHOST_POLICY.md` §1; the
production Rust compiler is used strictly as the differential oracle and the
C++ interpreter as the execution substrate.

## Commits

| Commit | Content |
|---|---|
| `38396b3` | Parser stage 4 groundwork: `: type` / `-> type` annotation capture, integer lexeme capture, int64-exact integer values (SHF parser fix), SHP009 |
| `0b8d8ee` | `semantic.mz` (947 lines): symbol table, scopes, SHS diagnostics, conservative type checking + `semantic_test.mz` (116 assertions) |
| `8440d49` | `mir.mz` (1,403 lines) + `mir_check.mz` (585 lines): AST→MIR lowering, interchange v1 writer, IEEE-754 bit derivation, structural verification + `mir_test.mz` (143 assertions) |
| `064cc91` | Corpus differentials: `corpus_semantic_test.mz`, `corpus_lower_test.mz`, frozen interchange parity (`parity_test.mz` + 10 programs + 8 oracle documents) |

Nothing is merged to `main`; the branch is for review.

## Scope delivered

1. **Symbol table and scoped environments** (`semantic.mz`): scope chain as
   maps keyed by depth (Mozhi value-semantics constraint: maps in array
   elements copy on read — see the note in `semantic.mz`), function /
   C-style-`for` / `for-in` scopes only (plain blocks, `if`/`while` bodies
   and match arms bind in the enclosing scope, exactly like the production
   interpreter's environments).
2. **Lexical scope resolution**: inward-out scope walk, then the builtin
   table (63 builtin functions + 7 auto-bound module namespaces
   `math json web http fs db template`), then the optional extern map
   (corpus-wide symbols modeling the interpreter's direct binding of plain
   imports).
3. **Variable declaration and duplicate declaration checks**: SHS002
   (warning — the runtime overwrites silently; the production *scalar
   frontend* errors) and SHS007 for parameters. The collection pass
   pre-binds top-level names so forward references and self-recursion
   resolve like the runtime's late binding.
4. **Undefined variable detection**: SHS001 on reads and compound-assign
   targets (runtime NAME001 wording `Undefined variable: 'x'`). Plain
   assignment creates bindings (runtime `env_assign` semantics).
5. **Function declaration and call validation**: SHS004 unknown function,
   SHS005 call of a known non-function, arity via SHS006 with production
   RUNTIME010 wording (`expects N arguments, got M` / `at least` / `at
   most`), defaults and rest parameters accounted for (min-args = params
   before the first default; rest absorbs extras).
6. **Parameter count and rest-parameter validation**: duplicate parameter
   warnings, arity checks above, `fn` literals bound with arity so call
   sites validate (and pre-bound so `let f = fn(n) { ... f(n-1) }`
   recursion resolves).
7. **Type checking and type mismatch diagnostics**: conservative lattice
   (Number String Bool Null Array Map Function Unknown), firing only when
   both operand types are definitely known. Error SHS010 mirrors the
   production RUNTIME001 texts exactly (`Cannot perform arithmetic on
   non-numbers`, `Cannot compare numbers with non-numbers`, `Cannot negate
   non-number`, `Cannot apply '!' to non-boolean`, `Cannot order boolean
   values`, `Cannot order null values`) and enforces declared contracts
   (`let x: int = "s"`, `fn f() -> int { return "s" }`). Warning SHS011
   flags dynamic retypes (language-permitted; the scalar MIR profile
   rejects them), SHS012 warns on argument/annotation mismatches.
8. **Return statement validation**: SHS008 `return outside function`, plus
   return-annotation contract checking; SHS009 for `break`/`continue`
   outside loops.
9. **Semantic diagnostic infrastructure**: SHS001–012 with
   `[code, message, line, col]` records, errors and warnings in separate
   lists, `se_check` returning `{ok, errors, warnings, funcs, fnorder,
   fnodes, stats}` — `ok` blocks lowering, warnings do not.
10. **AST-to-MIR lowering** (`mir.mz`): mirrors the production scalar
    frontend (`compiler/frontend/src/lib.rs`) instruction-for-instruction:
    `__entry` at module index 0 + declared functions in program order;
    typed slots (Number/Bool/String, parameters Number); operand snapshot
    copies (lhs copied to a fresh slot before the rhs lowers); `and`/`or`
    as short-circuit CFG; if/else-if/else with join blocks; while
    head/body/end; for entry/head/body/step/end with continue→step and
    break→end; `echo`/`print` → `print` + const 0; finish() with implicit
    entry `return 0`, the explicit-return requirement for other functions,
    and dead-block pruning + edge renumbering. `ml_f64_bits` derives
    IEEE-754 bit patterns arithmetically (exact normalization doublings +
    exact mantissa-bit extraction; Mozhi exposes no bit reinterpretation).
11. **MIR validation and structural verification** (`mir_check.mz`):
    adapted from the proven backend verifier (`native/mir_verify.mz`,
    production `Module::verify()`): budgets (256 functions / 256 slots /
    32 params / 4096 blocks / 100k insts / 1024 strings / 64 KiB strings /
    1 MiB name bytes), unique bounded names, entry takes no params,
    per-instruction slot typing, terminator edge bounds, `return` Number /
    `branch` Bool, worklist reachability, and the greatest-fixed-point
    forward must-initialization. `ml_lower` verifies every module it
    returns.

## MIR diagnostics (SHM namespace)

| Code | Meaning |
|---|---|
| SHM001 | unsupported construct in the scalar MIR profile: arrays, maps, indexing, method calls, for-in, match, fn literals, null, defaults, rest params, imports, nested fn, `**` |
| SHM002 | function must return a value on every path (scalar profile) |
| SHM003 | variable changes type |
| SHM004 | slot/block/string/instruction budget exceeded |
| SHM005 | assignment to constant |
| SHM006 | duplicate/reserved function, duplicate variable or parameter |
| SHM007 | undefined variable at lowering (globals/closures not supported) |
| SHM008 | lowering type violation (`! requires Bool`, `echo/print require one argument`, `call arity mismatch`, `unknown function`, `native for condition requires Bool`, `nonfinite literal`, bare `return`) |
| SHM009 | unreachable statement, break/continue outside loop |
| SHM010 | MIR verification failed (mc_module, MIR001-class messages) |

## Deliberate, documented divergences

1. **Semantic layer models the language; lowering models the scalar
   profile.** The C++ interpreter executes with globals visible to
   functions; the interchange MIR has no global section and the production
   scalar frontend rejects them (`undefined variable 'x' (globals/closures
   not supported)`). A program may therefore check clean and still be
   rejected at lowering — the same relationship production has between the
   interpreter and the scalar toolchain. All corpus files that lower
   unsuccessfully do so for the same reasons the production compiler gives.
2. **Warnings vs production errors.** Duplicate declarations, const
   reassignment and dynamic retypes execute fine on the interpreter, so the
   semantic layer warns (SHS002/003/011) and the *lowering* enforces the
   scalar profile's error (SHM006/005/003), mirroring `compiler/frontend`'s
   SRC002 texts.
3. **Annotations are recorded additively.** Production drops `: type` /
   `-> type`; SHF keeps them as extra AST fields (`type_ann`, `param_types`,
   `ret_ann`) plus the declaration keyword (`decl_kw`) and the integer
   lexeme (`raw`). Token consumption and all stage 3 diagnostics are
   unchanged; the frozen inventory was regenerated for line shifts.
4. **Integer values are now int64-exact (bug fix).** Stage 1–3 built
   integer nodes on the interpreter's `int()` builtin, which truncates
   through a 32-bit atoi (`int("5000000000")` → 705032704). `pa_parse_int`
   now accumulates in int64 arithmetic like the production strtoll and
   reports the production ERANGE class as new SHP009 with production's
   exact message. The production interpreter cannot express either check
   from `.mz` — this is a frontend-only fix.
5. **Exponent float literals (inherited stage 3 divergence).** The SHF
   lexer accepts `1e10`; the production interpreter's lexer does not (it
   splits into `1` + `e10`). The production *Rust* scalar toolchain accepts
   exponents, which the parity programs exploit. Test sources that run on
   the C++ interpreter use `float("1e10")` instead.
6. **Scalar profile `**` gap.** The Rust scalar frontend has no `**`
   either (parse error); the SHF lowering reports SHM001 with a clearer
   message. The SHF parser accepts `**` per the production grammar.

## Testing (all executed; commands and exit codes in the completion report)

| Suite | File | Static assertion sites | Result |
|---|---|---|---|
| Lexer (stage 1–3) | `lexer_test.mz` | 145 | pass, 0.02 s |
| Parser (stage 3 + 4 additions) | `parser_test.mz` | 333 | pass, 0.06 s |
| Semantic | `semantic_test.mz` | 116 | pass, 0.10 s |
| MIR lowering + verification | `mir_test.mz` | 143 | pass, 0.27 s |
| Interchange parity | `parity_test.mz` | 10 sites | pass, 0.17 s |
| Corpus semantic (39 files) | `corpus_semantic_test.mz` | 9 sites (loop-asserted per file) | pass, 0.6 s |
| Corpus lowering (27 files) | `corpus_lower_test.mz` | 9 sites (loop-asserted per file) | pass, 2.95 s |
| Native differential (stage 3) | `native_parse_test.mz` | 19 sites | pass, 1.81 s |
| std parse (stage 3) | `selfhost_parse_test.mz` | 23 sites | pass, 0.62 s |
| Dogfood (4 parts) | `selfhost_dogfood_test.mz` | part-asserted | pass, ~4 s total |

All Stage 3 suites pass unchanged (the parser additions are additive; the
frozen inventory was regenerated against the rebuilt production-parse
oracle, `scripts/prod_dump.cpp`, linked against the interpreter objects).

## Interchange parity (the strongest differential)

`parity/` holds ten scalar-profile programs and — for the eight the
production Rust compiler accepts — its own interchange v1 output (`mz
export`, mozhi 3.12.0 scalar toolchain). The Mozhi pipeline reproduces the
eight documents **byte-identically** (slot allocation order, CFG shapes,
string interning, `{"int":v}` vs `{"int_str"}` boundaries, `float_bits`
patterns, JSON escaping) and rejects the two programs production rejects
(string concatenation and string `+=` exceed the scalar profile's
Number-operand binary typing) with clean SHM diagnostics. The oracle
documents are frozen; regenerating them requires the Rust toolchain, which
stays outside the Mozhi-only test path per policy §6.

Corpus evidence: all 39 parse-clean `native/*.mz` + `std/*.mz` files
analyze with **zero semantic errors**; all 27 native files classify through
the lowering as structured SHM rejections (25 unsupported-construct, 2
host-builtin calls — the same classification the production compiler
gives); every lowered module verifies structurally.

## Self-hosting checks

`parser.mz`, `semantic.mz`, `mir.mz` and `mir_check.mz` each parse
themselves with zero errors (dogfood parts `lexparse` and `semir`); the
whole package is covered against the production-parse inventory. The
semantic analyzer's own source passes semantic analysis with zero errors
(`corpus_semantic_test.mz`).

## Performance (bootstrap interpreter, this sandbox)

| Operation | Time |
|---|---|
| `semantic_test.mz` (116 sites) | 0.10 s |
| `mir_test.mz` (143 sites) | 0.27 s |
| `parity_test.mz` (10 full pipelines) | 0.17 s |
| `corpus_semantic_test.mz` (39 files, 5,511 lines) | 0.6 s |
| `corpus_lower_test.mz` (27 files, 4,980 lines) | 2.95 s |

Dominant costs remain interpreter map allocation; the corpus tests keep
one process per memory class (the interpreter does not free per-file ASTs
until exit, and this sandbox has a 3 GiB budget).

## Limitations and next steps

- The scalar MIR profile is intentionally the production scalar frontend's
  subset. Extending the interchange (arrays/maps opcodes) is a backend
  project, not a frontend one.
- The semantic analyzer checks the constructs the corpus exercises; match
  arms, try/defer and inert declarations are walked conservatively (match
  arms fully; try/defer bodies fully; struct/enum/trait/impl bodies not at
  all — they are field/variant syntax the runtime never executes).
- The error-line attribution of the production interpreter mis-reports
  crashes raised inside imported modules (observed while debugging: a
  crash inside `mir_check.mz` was reported at the test file's line). Not
  fixable from `.mz`; noted as a substrate limitation.
- Stage 5 (planned): compiler driver (`build`/`verify` CLI behind the
  `mz` contract), optimizer integration with `native/opt_*.mz`, and the
  MZ-Safe Phase 2 ownership checks landing in the semantic layer.
