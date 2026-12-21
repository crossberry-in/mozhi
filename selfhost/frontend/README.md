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
# -> ...: all assertions passed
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

## Next stages (in order)

1. Driver: `build`/`verify` surface behind the existing `mz` CLI contract.
2. Optimizer integration with `native/opt_*.mz`.
3. MZ-Safe Phase 2 ownership checks landing in the semantic layer.
