# Mozhi 3.11.0 — Getting started (beginner)

Status: experimental native scalar profile, not full 3.10 language parity.

Check `mz --version` first. These commands target the **3.11.0 native** CLI, not
the npm 3.10 interpreter's `--mode native` build mode. Native runtime publication
and the still-unpublished installer are described in [installation](install.md).

## 1. Write a program

Save the following as `h.mz`:

```mozhi
fn add(a, b) {
    return a + b
}
let value = 40
value += 2
const greeting = "hello world"
echo(greeting)
echo(add(value, 0))
```

Expected output:
```text
hello world
42
```

## 2. Run source or build an artifact

```sh
mz check h.mz             # check without executing
mz run h.mz               # execute source
mz build h.mz             # create h.mzx
mz run h.mzx              # execute the compiled artifact
```

An `.mzx` artifact is **not a Linux executable**. Do not run `./h.mzx`, and do
not use `chmod +x` as a fix for its `Permission denied` error.

## 3. Build a directly runnable executable

```sh
mz build h.mz --standalone -o h
./h
```

Standalone embeds the program and lazy JIT/runtime; it is **not AOT**. It needs
no original source, separate MZX, installed Mozhi, Node or development compiler
at runtime. The matching Linux architecture, system loader/libraries and JIT
permission are still required. `mz build h.mz --standalone` without `-o` uses
`h.native`; run `./h.native`.

## 4. Learn the supported language

- [Variables](variables.md): `let`, `const`, `=` and compound updates.
- [Functions](functions.md): numeric parameters, explicit returns and recursion.
- [Language](language.md), [control flow](control-flow.md) and [types](types.md).
- [Build](build.md), [run](run.md), [standalone](standalone.md) and
  [troubleshooting](troubleshooting.md).

The same docs work offline: `mz help variables`, `mz help functions`,
`mz help build` and `mz help run`. Docs are compiled into each binary; Markdown
edits appear in offline help only after rebuilding/reinstalling that binary.

## Native stdin execution

`mz - < h.mz` and `mz run - < h.mz` execute UTF-8 source directly in memory
until EOF. Quoted heredocs and `cat h.mz | mz -` work too. No temporary source
file is needed. For artifact output use `mz build - -o h.mzx < h.mz`, then
`mz run h.mzx`. `mz check -` checks source from stdin without running it.

Source input is limited to 1 MiB and existing compiler/runtime quotas still apply.
`-` bypasses project config; it is not a filename or MZX stdin detector. See
[stdin](stdin.md) for heredocs, errors and limits. This phase does not add shell,
HTTP, JSON, Base64, filesystem or import APIs; see [stdlib status](stdlib.md).
