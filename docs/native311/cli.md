# Mozhi 3.11.0 — CLI reference

Status: experimental native profile; unsupported features are explicitly labeled.

mz --version | --help | help [TOPIC]
mz run [file] [--fuel N] [--deny-output] [--stats] [-O0|-O1]
mz build [file] [-o path] [--standalone] [-O0|-O1]
mz check [file] [-O0|-O1]
mz verify file.mzx
mz inspect file.mzx
Use --json before a command for JSON errors. MZX requires mz run, not direct OS
execution. An embedded standalone executes its own program, not this CLI.
Package/app/web commands are still absent in the native scalar profile.
