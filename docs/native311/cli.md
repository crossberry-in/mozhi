# Mozhi 3.11.0 — CLI reference

Status: experimental native scalar profile, not the npm 3.10 CLI.

```text
mz --version | --help | help [TOPIC]
mz run [file.mz|file.mzx] [--fuel N] [--deny-output] [--stats] [-O0|-O1]
mz build [file.mz|file.mzx] [-o path] [--standalone] [-O0|-O1]
mz check [file.mz|file.mzx] [-O0|-O1]
mz verify file.mzx
mz inspect file.mzx
```

| Task | Command |
| --- | --- |
| Run source | `mz run h.mz` |
| Build a MIR artifact | `mz build h.mz` (output: `h.mzx`) |
| Run that artifact | `mz run h.mzx`, **not** `./h.mzx` |
| Build an OS executable | `mz build h.mz --standalone -o h` |
| Run that executable | `./h` |
| Learn assignment/functions | `mz help variables`, `mz help functions` |

Use `--json` **before** the command for JSON errors: `mz --json check h.mz`.
No input for run/build/check uses current-directory `mozhi.toml` or `main.mz`;
explicit input bypasses project settings. See [build](build.md) for the strict
configuration subset and output naming. `--mode native` / `--release` belong to
the 3.10 CLI, not this profile. MZX is not made directly executable by `chmod`.

An embedded standalone executes its own program, not this CLI. It is lazy JIT,
not AOT. Package/app/web/REPL/test-runner commands are absent in this profile.

## Native stdin execution

`mz - < h.mz` and `mz run - < h.mz` execute UTF-8 source directly in memory
until EOF. Quoted heredocs and `cat h.mz | mz -` work too. No temporary source
file is needed. For artifact output use `mz build - -o h.mzx < h.mz`, then
`mz run h.mzx`. `mz check -` checks source from stdin without running it.

Source input is limited to 1 MiB and existing compiler/runtime quotas still apply.
`-` bypasses project config; it is not a filename or MZX stdin detector. See
[stdin](stdin.md) for heredocs, errors and limits. This phase does not add shell,
HTTP, JSON, Base64, filesystem or import APIs; see [stdlib status](stdlib.md).
