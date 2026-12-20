# SHF — Self-Hosting Frontend (Mozhi-implemented compiler core)

Mozhi-core compiler components written in Mozhi (`.mz`) itself, per
`docs/SELFHOST_POLICY.md` §1. This package is the seed of the 100%-Mozhi
compiler: it must never be reimplemented in Rust/C/C++.

## Components

| Stage | File | Status |
|---|---|---|
| 1. Lexer | `lexer.mz` | **complete (stage 3: production token set, UTF-8-safe)** |
| 2. Parser + AST | `parser.mz` | **complete (stage 3: full production grammar incl. match + rest params)** |
| 3. Semantic / MIR lowering | — | next |

Stage report: `docs/SELFHOST_STAGE3.md`.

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
  missing `=>` in match arm. Messages mirror the production parser's.
- Newline-aware where production is newline-blind; every program the
  production parser accepts parses here with the same first-error class on
  malformed input. Intentional divergences are documented in
  `docs/SELFHOST_STAGE3.md` §3.

## Running the tests

```sh
cd selfhost/frontend
../../interpreter/build/mozhi lexer_test.mz
../../interpreter/build/mozhi parser_test.mz
../../interpreter/build/mozhi native_parse_test.mz      # differential vs production: native/*.mz
../../interpreter/build/mozhi selfhost_parse_test.mz    # differential vs production: std/* + selfhost/*
# -> ...: all assertions passed
```

The differential harnesses compare the SHF parse inventory against
`native_inventory.mz`, a frozen snapshot produced by the **production C++
parser** (`tools/gen_inventory.py` + `tools/prod_dump.cpp`, a local oracle
built from interpreter sources). `parser.mz` parsing itself with zero errors
is the self-hosting milestone check. The execution substrate is the
production interpreter today; once the SHF driver bootstraps, this package
compiles under Mozhi itself.

## Next stages (in order)

1. Semantic checks + MIR lowering feeding `native/` backend inputs.
2. Driver: `build`/`verify` surface behind the existing `mz` CLI contract.
