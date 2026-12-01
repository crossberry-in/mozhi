# Mozhi 3.11.0 — Offline help index

> In a 3.12 development binary, this is the inherited 3.11 scalar manual.
> `mz help universal` documents 3.12 package additions; the 3.11 version and
> release statements below are historical, not a 3.12 release claim.

Status: experimental native profile; unsupported features are explicitly labeled.

Mozhi 3.11.0 native implementation is experimental and NOT full-language ready.
Run `mz help TOPIC` without internet, Node or any repository files.
Docs are compiled into the executable; matching Markdown is included in packages.
No environment path or current-directory document can override built-in help.

Beginner: getting-started, install, language, variables, types, functions, strings.
Intermediate: control-flow (if/else-if, while, C-style for), errors, build, run, examples.
Advanced: compiler, mir, mzx, jit, arm64-integers, runtime, standalone (including strip), security, benchmarking.
Reference: cli, troubleshooting, stdlib, collections, modules, objects, closures,
generics, iterators, async. Unsupported topics explain limitations, not fake APIs.

`mz --help` lists command syntax. `mz help unknown` exits 1 and lists topics.
Exact version 3.11.0 is a release target, not proof that release gates have passed.

## Start here

- [Getting started](getting-started.md): write `h.mz`, run source, build MZX or standalone.
- [Build](build.md) / [run](run.md): `mz build h.mz` then `mz run h.mzx`;
  for direct `./h`, use `mz build h.mz --standalone -o h`.
- [Language](language.md), [variables](variables.md), [functions](functions.md):
  supported syntax with complete runnable examples and expected output.
- [Troubleshooting](troubleshooting.md): why `./h.mzx` is not executable.

The manual describes the native scalar runtime, whose NXC `admin/mozhi@3.11.0`
publication is recorded in the [installer report](../MZ_INSTALLER_REPORT.md).
This does not imply full-language parity, npm 3.11 publication or a published
`admin/mz-installer`. Offline help updates require a rebuilt executable.

## Native stdin execution

`mz - < h.mz` and `mz run - < h.mz` execute UTF-8 source directly in memory
until EOF. Quoted heredocs and `cat h.mz | mz -` work too. No temporary source
file is needed. For artifact output use `mz build - -o h.mzx < h.mz`, then
`mz run h.mzx`. `mz check -` checks source from stdin without running it.

Source input is limited to 1 MiB and existing compiler/runtime quotas still apply.
`-` bypasses project config; it is not a filename or MZX stdin detector. See
[stdin](stdin.md) for heredocs, errors and limits. This phase does not add shell,
HTTP, JSON, Base64, filesystem or import APIs; see [stdlib status](stdlib.md).
