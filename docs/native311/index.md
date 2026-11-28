# Mozhi 3.11.0 — Offline help index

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
