# Mozhi 3.11.0 — mz run

Status: experimental native scalar profile, not full 3.10 language parity.

```sh
mz run h.mz                         # compile source in process and execute
mz build h.mz                      # create h.mzx, not a Linux executable
mz run h.mzx                       # verify and execute the artifact
mz run h.mzx --stats                # execution/compilation statistics on stderr
mz run h.mz -O1 --fuel 100000        # optional optimization and basic-block budget
```

```text
mz run [program.mz|program.mzx] [-O0|-O1] [--fuel N] [--deny-output] [--stats]
```

With no input, use the current directory's project entry or `main.mz`. An explicit
path bypasses project settings. `mz run` runs the entry, not a previously built
`[build] output`. MZX is decoded/verified before execution; source compiles to
verified MIR in process. Eligible functions lazily compile once on first invocation.
There is no implicit download, JS/C/VM fallback or compiler shell-out.

`--stats` prints compilation state/count/time/code size to stderr, separately
from program stdout. Fuel counts basic blocks, not wall-clock time; it is not a
security sandbox. `--deny-output` denies program output. Use `mz check h.mz` to
compile/verify source without executing, or `mz verify h.mzx` for an artifact.

To run without `mz`, build a **standalone executable**:

```sh
mz build h.mz --standalone -o h
./h
```

Do not run `./h.mzx` or try to fix it with `chmod +x`: MZX is not an OS executable.
Standalone is host-specific embedded lazy JIT, not AOT. See [build](build.md).

## Native stdin execution

`mz - < h.mz` and `mz run - < h.mz` execute UTF-8 source directly in memory
until EOF. Quoted heredocs and `cat h.mz | mz -` work too. No temporary source
file is needed. For artifact output use `mz build - -o h.mzx < h.mz`, then
`mz run h.mzx`. `mz check -` checks source from stdin without running it.

Source input is limited to 1 MiB and existing compiler/runtime quotas still apply.
`-` bypasses project config; it is not a filename or MZX stdin detector. See
[stdin](stdin.md) for heredocs, errors and limits. This phase does not add shell,
HTTP, JSON, Base64, filesystem or import APIs; see [stdlib status](stdlib.md).
