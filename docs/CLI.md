# Mozhi CLI Reference (v3.0)

The CLI binary is built from `interpreter/` (`make -C interpreter` produces
`interpreter/build/mozhi`).

## Commands

### mozhi / mozhi repl
Starts the interactive REPL with all native modules available.

### mozhi run <file.mz>  |  mozhi <file.mz>
Executes a script. Runtime errors print `Error: …` and exit 1.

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

### mozhi build [--release]
Verifies the project: loads mozhi.toml, parses the entry, and resolves
every import (native modules count as resolved). Emits `dist/<name>.mz`
— a single-file bundle with local imports inlined (import lines for bundled
modules are stripped; native imports stay). Fails on unresolved imports.

### mozhi version / mozhi help

## Exit codes

| Code | Meaning |
|------|---------|
| 0 | success |
| 1 | runtime error, test failure, unresolved import, or bad usage |
