# mozhi-lexer 0.1.0

A real native source-tooling lexer for Linux x64 and ARM64. It reads UTF-8 source
without executing it, returning tokens with exact lexemes, decoded values,
source spans and structured diagnostics. No Node.js, Rust toolchain or Mozhi
interpreter is required to run the released executables.

## Install and run

```sh
nxc install admin/mozhi-lexer@0.1.0
# Linux x64:
./nx_modules/mozhi-lexer/bin/linux-x64/mozhi-lexer --help
# Linux ARM64 (including Ubuntu in Noxs/proot on Android):
chmod +x ./nx_modules/mozhi-lexer/bin/linux-arm64/mozhi-lexer
./nx_modules/mozhi-lexer/bin/linux-arm64/mozhi-lexer --version
printf 'fn twice(n) { return n * 2 }\n' | \
  ./nx_modules/mozhi-lexer/bin/linux-arm64/mozhi-lexer --json
```

The binaries target Linux **glibc**, not Android's Bionic or Alpine's musl.
Run them inside Ubuntu/Debian, not directly in Termux. ARM64 is tested using
QEMU with a Linux ARM64 userspace; this does not prove every Android/proot
configuration works. No fixed execution-time guarantee is made.

Input defaults to stdin, or pass one filename (`-` also selects stdin).

```sh
mozhi-lexer input.mz                  # JSON document
mozhi-lexer --format ndjson input.mz  # header, tokens, diagnostics, summary
mozhi-lexer --format table input.mz   # escaped, tabular token display
mozhi-lexer --trivia input.mz         # retain comments, whitespace, initial BOM
mozhi-lexer --check input.mz          # diagnostics to stderr, no token output
mozhi-lexer --stats input.mz          # also emit summary JSON to stderr
mozhi-lexer --file --odd-name.mz      # filename beginning with a dash
```

Use the installed executable's full path, copy it onto your PATH, or make your
own shell alias before using the short command above. `nxc` does not create a
system-wide CLI shim.

## Tokenization profile

This is an **independent tooling profile**, not a replacement for Mozhi's C
runtime lexer and not a parser, type checker, compiler or code evaluator.
Lexically valid input need not be syntactically valid or runnable in Mozhi.

- All current brace-language operators, delimiters and keywords; longest match.
  `let`/`const` normalize to `CONST`; `fn`/`func` to `FN`; `not` to `BANG`.
- Decimal integers and floats, signed exponents, `0x` hex, `0b` binary, `0o` octal,
  and single underscores between digits. Numeric values are normalized **strings**,
  never rounded through machine floating point. Leading signs are separate tokens.
- Single/double quoted strings; backtick raw multiline strings. Escapes:
  `\n \r \t \0 \b \f \\ \" \' \xHH \u{HEX}`. `\xHH` decodes to a Unicode
  scalar in U+0000..U+00FF, not an arbitrary UTF-8 byte. Quotes cannot contain
  literal newlines. `${...}` is ordinary string text; interpolation is not parsed.
- `#`, `//` and nested `/* ... */` comments. Unterminated comments are errors.
- Unicode alphabetic identifiers plus `_`, ASCII digits after the first scalar,
  combining marks U+0300..U+036F and selected Tamil vowel/virama marks. This is
  not the complete Unicode XID or normalization algorithm; identifiers are not
  normalized. Whitespace follows Rust's Unicode whitespace classification.
- Extensions such as raw strings, base-prefixed numbers, single-quoted strings,
  `func`, and Unicode names may differ from the interpreter. Runtime parity is
  not claimed. A standalone NUL is an illegal character, not an EOF sentinel.

## Output contract (schema version 1)

The JSON document contains `schema_version`, `version`, `source`, `summary`,
`tokens`, and `diagnostics`. Tokens contain `kind`, exact `lexeme`, optional
`value`, and `span`. A span has inclusive `start` and exclusive `end`, each with
`offset`, `line`, and `column`. Offsets count **UTF-8 bytes starting at zero**;
lines and columns start at one. Columns count Unicode scalar values, not UTF-16
units, graphemes or terminal cells. Tabs count one column. CRLF counts one
newline; lone CR and LF also start a new line.

One EOF token is always included; it is zero-width. If truncated, EOF marks the
position where scanning stopped rather than the end of the unprocessed source.
With `--trivia` and no truncation, concatenating all lexemes exactly reproduces
the input. Diagnostics have `severity`, `code`, `message`, `span`, and `help`.
`MZL001`–`MZL009` belong to this tool, not the interpreter's `LEX` codes.

| Code | Meaning |
| --- | --- |
| MZL001 | Unexpected source character |
| MZL002 | Unterminated quoted or raw string |
| MZL003 | Invalid string escape |
| MZL004 | Unterminated block comment |
| MZL005 | Malformed numeric literal |
| MZL007 | Comment nesting limit exceeded |
| MZL008 | Token limit reached |
| MZL009 | Invalid library resource options |

Exit statuses: **0** valid lexical input; **1** lexical errors or truncation;
**2** usage errors, unreadable input or invalid UTF-8. JSON remains valid on
lexical errors. I/O/usage errors go to stderr. No stdout document is promised
for exit 2. NDJSON is an output format, not streaming input: the complete input
is read and tokenized before output. Broken stdout pipes are handled quietly.

Resource controls: `--max-input-bytes` (default 16 MiB, maximum 64 MiB),
`--max-tokens` (250,000, maximum 2,000,000), `--max-diagnostics` (100, maximum
10,000), `--max-comment-depth` (256, maximum 4,096). All must be positive
integers. EOF is outside the token limit. Whitespace/comments only count toward
the token limit when emitted. In-memory library callers must bound input size
and configure limits themselves. Token and decoded string ownership increases
memory usage beyond the source size. Invalid input is recovered where possible;
never assume partial tokens represent a complete valid program.

## Mozhi module metadata

```mozhi
import lexer from "mozhi-lexer"
echo(lexer.version())
echo(lexer.binary_path("arm64"))
```

This tiny module describes the tool only. It does **not** tokenize source or
import machine code. Use the native CLI for tokenization. The binary paths are
relative to the installed package directory, not your current working directory.

Release contents are manifests, this README, metadata module/tests/example,
executables and SHA-256 checksums. The native implementation and its test suite
are maintained in the Mozhi repository, not included in the distributed package.
