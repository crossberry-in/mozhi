# Mozhi 3.11.0 — mz build

Status: experimental native scalar profile, not full 3.10 language parity.

## Choose the output you need

| Command | Output | How to run it |
| --- | --- | --- |
| `mz build h.mz` | `h.mzx`, verified typed MIR artifact | `mz run h.mzx` |
| `mz build h.mz -o app.mzx` | Same artifact, custom name | `mz run app.mzx` |
| `mz build h.mz --standalone` | `h.native`, host Linux executable | `./h.native` |
| `mz build h.mz --standalone -o h` | Host Linux executable, custom name | `./h` |

```sh
mz check h.mz
mz run h.mz
mz build h.mz
mz verify h.mzx
mz inspect h.mzx
mz run h.mzx
mz build h.mzx --standalone -o h
./h
```

**Do not execute `./h.mzx`.** MZX is a program artifact for `mz run`, not an ELF
executable or a shell script. `Permission denied` is not fixed by `chmod +x`:
changing permissions does not turn MIR into a Linux executable. Use `--standalone`
for direct execution. The flag selects the format; an `-o` filename alone does not.

## Options and project defaults

```text
mz build [file.mz|file.mzx] [-o output] [-O0|-O1] [--standalone]
```

`-O0` is the default; `-O1` enables local constants/CFG optimization, not AOT.
With no input, use current-directory `mozhi.toml`, or `main.mz` if absent:

```toml
[project]
name = "hello"
entry = "main.mz"

[build]
mode = "mzx" # use "standalone" for a host executable
output = "dist/hello.mzx" # use "dist/hello" with standalone
opt_level = 0 # 0 or 1
```

Run `mz build`, then `mz run dist/hello.mzx`. With standalone mode/output, run
`./dist/hello`. `mz run` with no input runs the configured entry; it does not
execute an existing build output. Explicit input bypasses project settings.
Only the strict documented TOML subset is accepted; unsupported/duplicate settings
fail. The 3.10 flags `--mode native` / `--release` are not this CLI's build flags.

Standalone embeds MZX and the host runtime/JIT, **not AOT**. No source, separate
MZX, installed Mozhi, Node or compiler is needed to run the resulting executable.
It still requires matching Linux architecture, system loader/libraries and JIT
memory permission. `--native` fails clearly. See [standalone](standalone.md) or
`mz help standalone` for startup and GNU stripping details.

Outputs use exclusive temporary files and atomic rename; input overwrite/output
symlinks are rejected. Trusted output parents are not a filesystem sandbox.
Never run untrusted programs unconfined.

## Native stdin execution

`mz - < h.mz` and `mz run - < h.mz` execute UTF-8 source directly in memory
until EOF. Quoted heredocs and `cat h.mz | mz -` work too. No temporary source
file is needed. For artifact output use `mz build - -o h.mzx < h.mz`, then
`mz run h.mzx`. `mz check -` checks source from stdin without running it.

Source input is limited to 1 MiB and existing compiler/runtime quotas still apply.
`-` bypasses project config; it is not a filename or MZX stdin detector. See
[stdin](stdin.md) for heredocs, errors and limits. This phase does not add shell,
HTTP, JSON, Base64, filesystem or import APIs; see [stdlib status](stdlib.md).
