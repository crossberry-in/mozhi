# Mozhi CLI Reference — select your version

> Native 3.11 now accepts `mz -`, `mz run -`, `mz check -`, and
> `mz build - -o program.mzx` for bounded UTF-8 **source** input.
> [Stdin/heredoc reference](native311/stdin.md); [implementation scope](NATIVE_311_SCRIPTING_REPORT.md).
> This does not add shell permissions or host-library APIs.

## Live Development (interpreter 3.18.0+)

The full-language interpreter (3.18.0+) runs a live development session
on any `.mz` or `.mzx` file: watch, automatic restart, streaming output,
per-run diagnostics and a git-style diff of every change. Complete
reference: [LIVE_DEV.md](LIVE_DEV.md).

```sh
mz dev app.mz                  # watch + auto-restart + live output
mz dev app.mz --no-ui          # plain streaming (CI/pipe friendly)
mz dev app.mz --protocol       # JSON-lines events for editors
mz dev app.mzx                 # MZX target via MOZHI_MZX_RUNNER
mz run app.mz --watch          # same engine from run
mz diff app.mz                 # what the last restart changed
mz diff                        # git working-tree diff of .mz files
```

`mz dev` with no file argument keeps the project mode described below.

## Mozhi 3.11.0 experimental native CLI

Check `mz --version` before choosing commands. The native scalar CLI does not
implement the npm 3.10 package/app/web/REPL commands or `--mode native`.

```sh
mz check h.mz
mz run h.mz
mz build h.mz                       # produces h.mzx
mz run h.mzx                        # NOT ./h.mzx
mz build h.mz --standalone -o h
./h
mz help variables
mz help functions
```

MZX is a typed MIR artifact, not a Linux executable. `chmod +x h.mzx` cannot
fix that format difference. `--standalone` embeds the program and lazy JIT in a
host executable (not AOT); without `-o`, its output is `h.native`.
`run`/`build`/`check` without a path use current-directory `mozhi.toml` or `main.mz`.
Explicit paths bypass project settings. Use `-O0` (default) or `-O1`; place
`--json` before the command for JSON errors.

Use `let x = 1`, `x = 2`, `x += 1` and `const limit = 5`. A numeric function is
`fn add(a, b) { return a + b }`; use `echo(add(20, 22))` to print `42`.
Each `echo`/`print` call takes exactly one value. String/default function
arguments and imports shown in the 3.10 docs are not implemented here.

See the [native CLI reference](native311/cli.md), [build](native311/build.md),
[run](native311/run.md), [language](native311/language.md),
[variables](native311/variables.md) and [functions](native311/functions.md).

## Mozhi 3.10.0 reference (legacy/full-language CLI)

**The remaining commands and flags on this page target 3.10, not native 3.11.**

Mozhi is one language with one public CLI, available as `mozhi` and the
identical short alias `mz`.

```sh
npm install -g @crossberryweb/mozhi@latest
mz --version                       # Mozhi 3.10.0
mozhi --version                    # Mozhi 3.10.0
```

Use `@crossberryweb/mozhi@3.10.0` to pin this release. The npm package bundles
Linux x64/ARM64 runtimes. Native builds need a host C compiler, not a separate
Mozhi compiler or Rust installation. See [platform and build details](BUILD.md).

## Commands

### mozhi / mozhi repl
Starts the interactive REPL with all native modules available.

### mozhi run [file.mz]  |  mozhi <file.mz>
With a file, executes it in interpreter mode, regardless of `[build] mode`.
Without a file, `mozhi run` loads `mozhi.toml` and uses the configured project
mode; native mode builds and runs the executable. Without a project or file,
it reports the missing-script diagnostic.

Interpreter errors are reported as structured diagnostics on
stderr (codes, caret spans, suggested fixes, docs links — see
"Diagnostics" below) and the process exits 1. Program output goes to
stdout, diagnostics to stderr, so both can be piped independently.

### mz — short alias
The npm package and install.sh install a second command, `mz`, with
identical behavior (`mz run app.mz` == `mozhi run app.mz`, same binary,
same flags, same exit codes). If an unrelated executable named `mz`
already exists, install.sh leaves it untouched and says so.

### mozhi new <name> [--template web|minimal]
Scaffolds a project. The `web` template (default) creates main.mz with
routes/middleware, mozhi.toml, views/, public/, data/, tests/ and a passing
test suite. `minimal` creates just main.mz + mozhi.toml.

### mozhi dev
Loads mozhi.toml, exports MOZHI_HOST/MOZHI_PORT (config values or CLI
overrides), then runs the entry point in a loop:

- a watchdog thread watches the entry file, mozhi.toml and views/*.html;
- on change the server shuts down gracefully and the script restarts;
- if the script errors, dev waits for the next change and retries.

### mozhi serve [--host H] [--port P]
Same as dev without auto-reload. Configuration precedence:
CLI flags > environment (MOZHI_HOST / MOZHI_PORT) > mozhi.toml > defaults.

### mozhi test [dir]
Runs every `*.test.mz` in the directory (default `tests/`), each in a fresh
interpreter. Prints PASS/FAIL per file and a summary; exit 1 on any failure.

### mozhi fmt [path]
Re-indents `.mz` files with 2-space indentation. String, char and comment
literals are respected; trailing whitespace is trimmed; files get a final
newline. Operates on a file or all `.mz` files in a directory.

### mozhi lint [path]
Parses every file (reporting parse errors) and warns about assignments
inside `if` conditions (`if x = 5`). Exit 1 when parse errors exist.

### mozhi build [--mode interpreter|native] [-o path] [--release|--debug]
In default `interpreter` mode, verifies the project: loads mozhi.toml, parses the entry, and resolves
every import (native modules count as resolved). Emits `dist/<name>.mz`
— a single-file bundle with local imports inlined (import lines for bundled
modules are stripped; native imports stay). Fails on unresolved imports.

`[build] mode = "native"` selects the native executable build mode;
`output = "dist/release/app"` sets the executable location and `release =
true/false` selects optimization/debug settings. In npm 3.10.0 the compiler is
linked into the same executable: no `mozhi-fast` installation is required and
`MOZHI_FAST_BIN` is ignored. A host `cc` (or an executable path in `CC`) and
its development libraries are required only when creating native binaries.

```sh
mozhi build --mode native --release -o dist/release/tool
mz build --mode native --debug -o debug/tool
mz build --mode interpreter -o dist/tool.mz
```

`mz run` with no file runs the configured project mode; explicit `.mz`
execution stays interpreted. Native compiler failures currently use plain
`mozhi build:` diagnostics; do not assume the interpreter JSON schema for
that path.
Native mode currently supports a numeric subset and rejects imports and
dynamic features. See **[Project builds and native releases](BUILD.md)** for
configuration, supported features, limits and package binary publishing.

### mozhi import <file> --to mz [-o out.mz]
Converts a foreign-language source file to Mozhi source (the textual IR)
using the matching frontend. Implemented: **python `.py`** (frontend v0.1
subset — see docs/UNIVERSAL_IMPORT.md for the supported constructs, the
explicitly rejected ones, and the documented semantic divergences).
Diagnostics are positioned in the original source. The output is plain
Mozhi and can be reviewed or executed directly. At run time, Mozhi
programs can also import foreign modules directly:
`import python "module.py" as alias` (same subset, converted in-process;
other languages are reserved grammar and report `MZFR001` until their
frontends ship).

### MZX 2.0 packages (`mz build --format mzx`, `mz inspect`, `mz verify`)
Owned by the experimental native compiler CLI (see "Mozhi 3.11.0
experimental native CLI" above and docs/UNIVERSAL_312_FORMAT.md), not by
the full-language interpreter commands documented in this section. A
converted `.mz` file can be packaged with that toolchain when it has been
built locally.

### mz app ... (app platform, launcher-side)

Handled natively by the npm launcher (no interpreter start). The full
lifecycle — `.mz` sources -> `.pkg` release -> install -> launcher -> full
window — is documented in the **[app guide](APPS.md)**.

```
mz app new <name> [dir]        scaffold an app project (--id, --label, --port)
mz app check [dir]             validate manifest, entry, icon, window config
mz app build [dir]             verify (mozhi build) + assemble dist/<name>-<version>.pkg
mz app install <pkg|dir>       install into ~/.mozhi/apps/<id>/ (--local for ./.mozhi/apps)
mz app list                    table of installed apps (id, name, version, window)
mz app open <id|dir>           start the app and open its full window (--no-open for headless)
mz app home                    launcher home screen; type a number to open that app
mz app uninstall <id>          remove an installed app
```

`.pkg` integrity: installs verify every file against the package's
`MANIFEST.txt` SHA-256 entries and reject corrupt archives. Re-installing
the same app id upgrades it in place. Tests: `tests/app_test.sh`.

### mozhi version / mozhi help

## Global options

Placed before any command (both `mozhi` and `mz`):

| Flag | Effect |
|------|--------|
| `--json` | machine-readable diagnostics (JSON) on stderr |
| `--no-color` / `--color` | force plain text / ANSI colors (default: auto) |
| `--verbose` / `-v` | also show grouped cascade diagnostics |
| `--no-ai` | disable AI Diagnosis |
| `--ai` | force-enable AI Diagnosis (default: interactive terminals only) |
| `--fuel N` | execution fuel limit; exceeding it stops the run with `RT002` (env `MOZHI_FUEL`) |

`NO_COLOR` and `MOZHI_NO_COLOR` disable colors; `MOZHI_DIAG_WIDTH`
bounds the output width (default 100, terminal width if smaller).

## Error intelligence commands

| Command | Purpose |
|--------|---------|
| `mozhi errors` | most recent recorded error (smart layout) |
| `mozhi errors --last \|--history \|--json \|--clear \|--code CODE` | inspect the error history |
| `mozhi explain CODE` | cause, suggestion, fix and docs URL for any code |
| `mozhi check <file...>` | static verification (parse + warnings), no execution |
| `mozhi doctor` | environment health check (`--json` supported) |
| `mozhi fix <file>` | preview safe automatic fixes (diff); writes only with `--apply` |
| `mozhi bg` | pixel-art error UI background (MZ crest); `--json` descriptor |

History store: `$MOZHI_ERROR_LOG` > `$XDG_CACHE_HOME/mozhi/errors.jsonl`
> `~/.cache/mozhi/errors.jsonl`. Disable with `MOZHI_NO_ERROR_HISTORY=1`
or `MOZHI_ERROR_LOG=off`. Pruned to 500 records; nothing is written on
success. Full details: `docs/ERROR_ENGINE.md`.

Pixel-art background: `mozhi bg` renders the 42x12 MZ crest (ANSI
truecolor cells, plain ASCII with `--no-color`, JSON with `--json`).
`mozhi doctor` shows the crest by default; `MOZHI_BG=0` disables it
everywhere and `MOZHI_BG=1` opts the `errors`/`explain` views in.
The Go TUI mirrors it via `mozhi-tui bg`.

## Diagnostics

Every error carries a stable code (`LEX001`, `PARSE002`, `NAME001`,
`RUNTIME004`, ...), the file/line/column span with a caret, a reason, a
suggested fix where available, and the official documentation URL
`https://crossberry-in.github.io/mozhi-doc/errors/<CODE>`. Each code
maps to one unified family (`SRC001`, `SRC002`, `TYP001`, `IMP001`,
`BLD001`, `RT001`, `RT002`, `MEM001`, `ABI001`, `IO001`, `USG001`);
see `mozhi explain` and the [error code pages](https://crossberry-in.github.io/mozhi-doc/errors/).

```text
error[LEX001]: illegal character in source
  --> app.mz:1:16
 1 | echo(string(5 ^ 3))
   |                ^
   |
reason: the character '^' is not part of the Mozhi language
help:   exponentiation is written with '**' in Mozhi, e.g. 5 ** 3
docs:   https://crossberry-in.github.io/mozhi-doc/errors/LEX001
```

Independent errors are each reported; consequences of one root cause are
grouped under it (shown with `--verbose`, counted as "suppressed"
otherwise). Identical duplicates collapse.

### JSON output (`--json`)

Diagnostics are printed to stderr as JSON, schema
`mozhi.diagnostics.v1`:

```json
{
  "schema": "mozhi.diagnostics.v1",
  "file": "app.mz",
  "diagnostics": [
    {
      "code": "LEX001",
      "severity": "error",
      "category": "lexer",
      "message": "illegal character in source",
      "reason": "the character '^' is not part of the Mozhi language",
      "help": "exponentiation is written with '**' in Mozhi, e.g. 5 ** 3",
      "file": "app.mz",
      "line": 1,
      "column": 16,
      "endLine": 1,
      "endColumn": 16,
      "documentation": "https://crossberry-in.github.io/mozhi-doc/errors/LEX001",
      "suppressed": false,
      "related": []
    }
  ],
  "summary": {"errors": 1, "warnings": 0, "info": 0, "hints": 0, "suppressed": 6}
}
```

Coordinate conventions: lines and columns are 1-based; a column counts
Unicode code points (a tab counts as one); `endColumn` is inclusive.
With `--ai` an extra top-level `{"ai": {"status", "suggestion"}}` object
is appended.

## AI Diagnosis

Interactive runs attach a free AI explanation under the local
diagnostics when errors occurred: no API key, account, or payment. The
context sent is minimal (≤4 error entries + ≤1.2 KB of source around
the first error) and scrubbed of anything resembling a credential.
Suggestions are advisory and clearly marked as possibly wrong; they are
never executed and never modify files. Any failure prints one line
(`AI Diagnosis unavailable: …`) plus the error-index link and leaves
the exit code untouched.

Environment: `MOZHI_NO_AI=1` (strongest off switch), `--no-ai`,
`--ai` / `MOZHI_AI=1` (force, also in scripts), `MOZHI_AI_TIMEOUT_MS`
(default 20000), `MOZHI_AI_ENDPOINT` (replace the service),
`MOZHI_AI_MODEL` (override the model id sent to the service),
`MOZHI_AI_MAX_CONTEXT` (default 1200 bytes).

## Exit codes

| Code | Meaning |
|------|---------|
| 0 | success |
| 1 | runtime error, parse error, test failure, unresolved import, or bad usage |
