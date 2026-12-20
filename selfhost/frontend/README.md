# SHF — Self-Hosting Frontend (Mozhi-implemented compiler core)

Mozhi-core compiler components written in Mozhi (`.mz`) itself, per
`docs/SELFHOST_POLICY.md` §1. This package is the seed of the 100%-Mozhi
compiler: it must never be reimplemented in Rust/C/C++.

## Components

| Stage | File | Status |
|---|---|---|
| 1. Lexer | `lexer.mz` | **working, tested** |
| 2. Parser + AST | — | next |
| 3. Semantic / MIR lowering | — | planned |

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
  `**` power, `?.` / `??`, compound assignments, reserved-inert keywords
  (`struct enum trait impl try catch defer throw async await`).

## Running the tests

```sh
cd selfhost/frontend
../../interpreter/build/mozhi lexer_test.mz
# -> lexer_test: all assertions passed
```

The execution substrate is the production interpreter today; once the SHF
parser and driver bootstrap, this package compiles under Mozhi itself.

## Next stages (in order)

1. Parser producing an AST record model (mirrors production precedence).
2. Semantic checks + MIR lowering feeding `native/` backend inputs.
3. Driver: `build`/`verify` surface behind the existing `mz` CLI contract.
