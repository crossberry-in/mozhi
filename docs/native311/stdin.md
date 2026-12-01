# Mozhi 3.11.0 — Terminal scripts and stdin

Status: implemented native scalar stdin execution; host-library scripting is not
implemented yet. No Python, JavaScript, Node, external compiler or temporary
source file is used by the installed runtime.

## Execute source until EOF

```sh
mz - <<'MZ'
echo("Hello from Mozhi")
let x = 100
echo(x * 2)
MZ
```

This prints `Hello from Mozhi` and `200`, each on its own line. The shell handles
`<<` and the delimiter; Mozhi receives UTF-8 source bytes on stdin until EOF.
Any delimiter supported by your shell works. Quoting it prevents the shell from
expanding `$variables`, backticks or command substitutions in the script:

```sh
mz - <<'MOZHI'
echo("Custom delimiter")
MOZHI
```

A script's source, without the shell command or delimiters, is normal Mozhi:

```mozhi
echo("Hello from Mozhi")
let x = 100
echo(x * 2)
```

Expected output:
```text
Hello from Mozhi
200
```

## Pipelines, redirection and existing commands

```sh
cat program.mz | mz -
mz - < program.mz
mz run - < program.mz
mz check - < program.mz
mz build - -o program.mzx < program.mz
mz run program.mzx
mz build - --standalone -o program < program.mz
./program
```

`mz -` is shorthand for `mz run -`. It treats `-` as **source input**, never a
filename or an automatic MZX detector. `mz run file.mz`, `mz build file.mz`,
`mz verify file.mzx` and the other file commands retain their behavior. To refer
to a file literally named `-`, use its path such as `./-` instead of the sentinel.
`verify`/`inspect` require MZX files; they do not accept source on stdin.

An explicit `-` bypasses `mozhi.toml` and `main.mz` lookup, just like an explicit
source path. `build -` requires `-o`; no implicit `-.mzx` is created. Output `-`
is rejected, rather than mixing binary artifacts with terminal output.
`.mzx` artifacts still require `mz run`; standalone remains embedded lazy JIT,
not AOT. See [build](build.md) and [standalone](standalone.md).

## Limits and errors

```sh
mz - -O1 --fuel 100000 --stats < program.mz
mz - --deny-output < program.mz
mz --json - < program.mz
```

- Maximum source size is **1,048,576 bytes (1 MiB)**, the same shared limit used
  by the native frontend. The CLI reads at most one byte beyond the limit to
  detect overflow, then rejects it before compilation or execution.
- Frontend token/nesting/literal/MIR budgets, runtime fuel/depth/output and JIT
  code-memory limits remain in force. Fuel is a basic-block budget, not a timer.
- Input must be UTF-8; invalid UTF-8 and NUL are rejected, not replaced silently.
- Empty, whitespace-only or comment-only source succeeds with no program output.
- Read errors and oversized input exit 1. Lexical/parser errors include
  `<stdin>:line:column`, with 1-based Unicode-character columns and the existing
  byte offset. Lowering/runtime failures include `<stdin>` but do not invent
  precise spans that the current compiler does not track.
- Errors preserve native diagnostic codes; `--json` emits the existing JSON
  error envelope. Success exits 0; compile/runtime failure exits 1.
- No current API gives a script direct control over the process exit code.
- Source is buffered in memory until EOF, never written to a temporary source
  file. Input waiting has no wall-clock deadline; the caller can close the pipe
  or use an OS-level timeout. A source reader that never reaches EOF will wait.

`mz -` executes **code**: do not pipe untrusted remote responses into it. This
phase adds no network, filesystem or subprocess capability. The native profile
still cannot import shell/http/fs/json/base64/pathlib, and `--allow-shell` is not
an accepted permission flag yet. The proposed download/package automation script
is not supported. See [standard library status](stdlib.md) and [shell status](shell.md).

Offline help is embedded: rebuild/reinstall to get `mz help stdin` in a binary.
These source changes do not update the already published immutable runtime.
