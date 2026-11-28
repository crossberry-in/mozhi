# Mozhi 3.11.0 — mz run

Status: experimental native profile; unsupported features are explicitly labeled.

mz run [program.mz|program.mzx] [-O0|-O1] [--fuel N] [--deny-output] [--stats]
No input: project entry or main.mz. MZX is decoded/verified before execution;
source is compiled to verified MIR in process. Eligible functions lazily compile
once on first invocation. --stats prints compilation state/count/time/code size
to stderr. Fuel counts basic blocks, not wall-clock time. --deny-output denies
program output. No implicit downloads, JS/C/VM execution fallback or shell-outs.
