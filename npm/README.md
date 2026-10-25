# @crossberryweb/mozhi — official npm distribution

The [Mozhi](https://crossberry-in.github.io/mozhi-doc/) programming language,
delivered as pre-built native binaries through npm.

Installing this package gives you **two equivalent commands**:

```bash
mozhi run app.mz     # canonical command
mz run app.mz        # short alias — same binary, identical behavior
```

Both are installed by npm from the same launcher, so `mz` and `mozhi` are
always in sync: same version, same flags, same exit codes.

## Requirements

- **Node.js ≥ 22** — any currently supported release line: 22.x (Maintenance
  LTS), 24.x (LTS) or 26.x (Current). Node.js 14, 16, 18 and 20 have reached
  end of life and are no longer supported; on those lines the launcher still
  works (it only uses `child_process`, `fs` and `path`) but prints a one-time
  end-of-life notice. The interpreter itself is a fully static native binary —
  Node.js only runs the tiny launcher shim.

## What you get (v3.2.1)

- **Precise error diagnostics**: every error carries a stable code
  (`LEX001`, `PARSE002`, `NAME001`, ...), a caret span under the exact
  token, a suggested fix, and a link to its documentation page.
- **Free AI Diagnosis** (opt-in for scripts, automatic in interactive
  terminals): an anonymous, keyless service explains the error — no API
  key, no account, no payment. Disable with `--no-ai` or `MOZHI_NO_AI=1`.
  Failure of the service never affects the local diagnosis or exit code.
- **Machine-readable output**: `mozhi --json run app.mz` emits
  `mozhi.diagnostics.v1` JSON to stderr (codes, spans, docs URLs).
- Native modules: `web` (HTTP server), `json`, `fs` (sandboxed),
  `db` (SQLite), `math`, `template`, `http` client.

## Usage

```bash
mozhi run app.mz     # run a script (plain: mozhi app.mz)
mz run app.mz        # identical
mozhi new myapp      # scaffold a project (web | minimal)
mozhi dev            # auto-reload dev server
mozhi test tests/    # run *.test.mz suites
mozhi lint src/      # parse checks with error codes
```

## Platform support

Bundled binaries (fully static musl builds, SQLite vendored — work on
glibc distros, Alpine, Termux/Noxs):

- `linux-x86_64`
- `linux-arm64`

macOS / Windows: use the installer
`curl -fsSL https://github.com/crossberry-in/mozhi-doc/raw/main/install.sh | bash`
(it installs `mozhi` and the `mz` alias too).

## Diagnostics & AI Diagnosis

```text
error[LEX001]: illegal character in source
  --> app.mz:1:14
 1 | echo(string(5 ^ 3))
   |              ^
reason: the character '^' is not part of the Mozhi language
help:   exponentiation is written with '**' in Mozhi, e.g. 5 ** 3
docs:   https://crossberry-in.github.io/mozhi-doc/errors/LEX001
```

Every `docs:` URL is a real page in the official error reference.
See `mozhi help` for all output flags (`--json`, `--no-color`,
`--verbose`, `--no-ai`, `--ai`).

## Links

- Documentation: https://crossberry-in.github.io/mozhi-doc/
- Error code reference: https://crossberry-in.github.io/mozhi-doc/errors/
- Source/issues: https://github.com/crossberry-in/mozhi
