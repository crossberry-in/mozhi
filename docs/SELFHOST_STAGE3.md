# SHF Stage 3 — Complete Mozhi Frontend Grammar (match, rest params, full parser)

Status: **complete**. Branch `feat/selfhost-mz-frontend`, three commits on
top of the stage 1 lexer (`de1586e`), base `96be1c1` (origin/main). All
implementation is Mozhi (`.mz`) per `docs/SELFHOST_POLICY.md` §1; the
production Rust/C++ code is used only as the reference grammar and the
frozen test oracle.

## Commits

| Commit | Content |
|---|---|
| `118e587` | Lexer stage 3: `=>` and `...` tokens, UTF-8 string-byte preservation, `..` diagnostic, regression tests |
| `1183524` | Parser + AST (`parser.mz`, 1,459 lines) and `parser_test.mz` (304 assertions) |
| `07c7a6a` | Differential parse harness vs the production parser (native + selfhost) |

Nothing is merged to `main`; the branch is for review.

## Scope delivered

### 1. Lexer completion (`lexer.mz`)

- `=>` (fat arrow) is a two-character operator token; longest-match order
  preserved (`==` `>=` `=` `->` unaffected).
- `...` (ellipsis) introduces rest parameters. A bare `..` is not a Mozhi
  token (the production lexer reports it illegal): the SHF lexer emits one
  `SHX001` diagnostic and recovers, instead of lexing two lone dots.
- UTF-8: string-literal bodies and unknown-escape recovery accumulate source
  bytes via `slice()` instead of `char()`, which rejected bytes >= 128
  (interpreter `RUNTIME009` crash). Multi-byte sequences are preserved
  verbatim inside strings; columns stay byte-oriented, matching the
  production lexer. Non-ASCII bytes outside strings/comments produce one
  `SHX001` per byte, mirroring production `LEX001` "byte 0x%02X...".
- Keyword set completed to the production keyword list: `const`,
  `public`, `private` were missing from the stage 1 table and are required
  by the production grammar (`const` is the canonical alias of `let`;
  `pub`/`public`/`private` are visibility keywords).
- Existing token records `[type, value, line, col]`, positions and
  diagnostics (`SHX001`-`SHX004`) are unchanged for ASCII input; all stage 1
  tests pass untouched.

### 2. Parser + AST (`parser.mz`, pure Mozhi)

Full production grammar, ported from `interpreter/src/parser.cpp`:

- Pratt expression parser with the production precedence ladder
  `lowest < assign < or < and < equality < comparison < sum < product <
  power < prefix < call < index`, including `**` (left-associative, as in
  production), `??` at `or` precedence, `?.`/`.` at call precedence,
  right-associative `=`.
- Statements: `let`/`const` (synonyms), `fn` declarations, `if`/`else`/
  `else if`, `while`, C-style `for`, `for-in`, `return`/`break`/`continue`,
  `import` (module, dotted, alias, `alias from "pkg"`, language imports),
  `from <pkg> import a, b`, `pub`/`public`/`private` modifiers, the
  reserved-inert `struct enum trait impl try defer`, and `match`.
- **match**: statement-position `MatchExpression` (production parses `match`
  only at statement position; `let x = match ...` is an error in production
  and in SHF). Arms are `pattern => body` with `_ =>` default; bodies are
  blocks or single expressions; patterns are full expressions.
- **Rest parameters**: `...name` in `fn` declarations and `fn` literals,
  production grammar exactly (must be last, single; `: type` annotations and
  `= default` values supported; `...rest` after defaulted parameters allowed;
  trailing comma rejected).
- Diagnostics `SHP001`-`SHP008` mirror production `PARSE001`/`PARSE002`/
  `PARSE004`/`PARSE005` semantics (SHP004 = production PARSE005 at end of
  input). Rest-parameter messages match production strings exactly:
  "Rest parameter must be the last parameter" (SHP005), "Only one rest
  parameter is allowed" (SHP006), "required parameter '...' cannot follow a
  parameter with a default value" (SHP007), "Expected '=>' ..." (SHP008).
- Error recovery: match arms resync at the next line boundary; failed
  statements skip to the next separator; malformed calls/params produce the
  production first-error class.

AST: node maps `{"type", "line", "col", ...}` with field names mirroring the
production `NODE_*` structs (`interpreter/include/ast.h`,
`interpreter/src/ast.cpp`): `program identifier integer float string boolean
null prefix infix power assign compound_assign block if while for for_in
function func call array index return break continue const expression match
case import map struct enum trait impl try defer method_call`. Lists are
arrays; every node keeps its source line/column.

### 3. Deliberate, documented divergences

1. **match block-bodied arms parse correctly.** Production's arm loop cannot
   distinguish an arm block's closing brace from the match's own brace:
   verified with the production parser — `fn f(x) { match x { 1 => { return
   2 } } }` yields 1 error and `match x { 1 => "one" 2 => { return 2 } _ =>
   "other" }` yields 2+ errors, on one line and across lines. The SHF parser
   is newline-aware, separates arms by line, and parses mixed arm bodies
   correctly. Every match production parses cleanly parses identically here.
2. **Newline-aware boundaries.** The SHF lexer emits significant newline
   tokens (production drops them). The parser treats newline/`;` runs as
   statement separators and terminates expressions at end of line.
   Consequences: (a) two adjacent array literals on one line chain as an
   index expression exactly like production (`[1] [2]` = `([1])[2]`), but on
   separate lines they are two statements; (b) an operator that *starts* a
   line (`x\n+ y`) is not an expression continuation, while a trailing
   operator before the newline (`x +\ny`) is (production accepts both;
   the native/std corpora contain the trailing form 0 times as a bare
   continuation and the SHF form everywhere else).
3. **`as`/`from` are SHF keywords** (stage 1 decision; production treats
   them as identifiers). Same programs parse; `as`/`from` as variable names
   are rejected by SHF. Visible only in error-recovery cascades (one extra
   cascade diagnostic for invalid `import <lang> ...` without `as`).
4. **Error-recovery cascade counts** on malformed input may differ slightly
   (SHF recovery skips to line boundaries; production re-parses garbage as
   statements). First-error codes and messages match production; verified
   case-by-case in `parser_test.mz`.
5. **Mozhi value semantics**: array index reads are copies, map values are
   references; parser state is therefore a map (`{"toks","pos","errs","opens"}`).
   Documented in `parser.mz` because it is a Mozhi-language constraint every
   self-host component will hit.

## 4. Testing (all executed; commands and numbers in the final report)

| Suite | File | Assertions | Result |
|---|---|---|---|
| Lexer | `lexer_test.mz` | 145 | pass (8 ms) |
| Parser | `parser_test.mz` | 304 | pass (51 ms) |
| Differential: native backend | `native_parse_test.mz` | 1,826 | pass (1.8 s) |
| Differential: std + selfhost | `selfhost_parse_test.mz` | 1,393 | pass (4.2 s) |
| **Total** | | **3,668** | **all pass** |

The differential harnesses parse all 27 `native/*.mz` files (4,980 lines),
all 13 `std/*/*.mz` files and the 7 selfhost frontend files (including
`parser.mz` parsing itself, zero errors — the self-hosting check for this
stage; 3,565 lines combined), and compare every top-level function against
`native_inventory.mz`, a frozen snapshot of the **production parser's** own
parse (name, param count, rest param, default count, visibility, line) for
402 functions / 31 consts / 92 imports. The snapshot is generated by
`tools/gen_inventory.py` from `tools/prod_dump.cpp`, a local oracle linked
against the production interpreter sources (production C++ used strictly as
a test oracle, per policy §6).

Known exception: `std/regex/regex.mz` declares `fn match(...)` — `match` is
a keyword, the production parser itself fails on that file ("Expected
function name", 6 errors). SHF reproduces the same failure class; the file
is pinned in the harness as a reproduction test.

## 5. Performance (bootstrap interpreter, this sandbox)

| Operation | Time |
|---|---|
| Lex+parse 27 native files (4,980 lines) | 1.8 s (~2,750 lines/s) |
| Lex+parse 13 std + 7 selfhost files (3,565 lines) | 4.2 s (~850 lines/s) |
| `parser_test.mz` (304 assertions) | 51 ms |
| `lexer_test.mz` (145 assertions) | 8 ms |

Dominant costs are interpreter object allocation (map-per-node) and string
concatenation in the lexer. The harness is split into two processes because
the interpreter does not free per-file ASTs until exit (a combined run
exceeds the 4 GB sandbox budget).

## 6. Interpreter regression (execution substrate)

`make test` in `interpreter/` passes end to end: asm_ops, unified_build,
pkg_resolve (23/23), native_mz_backend (43 passed / 0 failed / 40 skipped
assembly-only), native_build, live_dev, the ten `tests/*.test.mz` suites,
py_import, and the bash suites (integration, hardening, lang_features,
http_client, diagnostics, ai, mz_alias, pkg, pkg_native, pkg_fast 58/58,
app 22/22, py_frontend, import_mzx, mzx_module, error_engine). The only
initial failure was environmental (`native_mz_backend_test.py` requires the
Rust `mz` binary; after `cargo build -p mozhi` it passes) — unrelated to
these `.mz`-only changes.

## 7. Limitations and next steps

- The SHF parser is validated against the production parser on real code,
  but it does not yet evaluate: stage 4 is semantic checks + MIR lowering
  (the planned next SHF stage).
- `for ;;` (empty C-style clauses) is rejected by SHF; production also
  misparses it (verified), so no working production program is excluded.
- Production's `Only one rest parameter is allowed` (and SHF's `SHP006`) is
  unreachable through the grammar in both implementations (the last-param
  check fires first); kept for parity.
- Interpolated strings: production's `NODE_INTERPOLATED` exists in `ast.cpp`
  but no production lexer/parser produces it; SHF matches production today.
- The `-`/`!` operators and `not` produce prefix nodes with the same `op`
  values as production ("not" stays the keyword's literal, production
  `TOKEN_BANG` has literal "not").
