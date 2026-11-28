# Mozhi 3.11.0 — mz build

Status: experimental native profile; unsupported features are explicitly labeled.

mz build [file.mz|file.mzx] [-o output.mzx] [-O0|-O1] [--standalone]
Default output is MIR-only MZX. With no input use current-directory mozhi.toml
or main.mz. A strict [project] entry and [build] mode="mzx"|"standalone", output,
opt_level=0|1 subset is accepted. Unsupported/duplicate settings fail.
--standalone embeds MZX and the host runtime/JIT, not AOT. --native fails clearly.
Explicit input bypasses project settings. Outputs use exclusive temporary files
and atomic rename; input overwrite/output symlinks are rejected. Trusted output
parents are not a filesystem sandbox. Never run untrusted programs unconfined.

Standalone startup and GNU stripping are described by `mz help standalone`.
The ELF payload section survives ordinary strip operations; damaged/missing payloads
produce errors, not CLI usage. Rebuild old EOF-trailer standalone files with the
fixed mz; stripping an old binary may already have deleted its embedded program.
