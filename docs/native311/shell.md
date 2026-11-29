# Mozhi 3.11.0 — Shell scripting status

**Shell/subprocess execution is not implemented in the native scalar runtime.**
`mz help shell` reports status; it is not proof of an available shell module.

`mz -` can now execute supported Mozhi source from a heredoc, pipeline or file
redirection. This does not execute commands inside the script or make the host
shell part of the language. The host shell handles heredoc delimiters and piping
before native Mozhi receives source. See [stdin](stdin.md).

`import shell`, `shell.run`, `shell.exec`, `shell.exec_args`, `shell.cwd`,
`shell.env`, `shell.exit` and the proposed `--allow-shell` switch are not available
in this phase. Unsupported commands/syntax fail, without running subprocesses.
No example requiring these APIs is advertised as working.

The next implementation must add verified dynamic values and structured results,
then explicit per-run subprocess capabilities defaulting to denied. It must
prefer argument-array execution; shell command-string interpretation must be
explicit. It must enforce timeout and combined output-size quotas while draining
both pipes, clean up child processes, handle UTF-8/binary errors, redact secrets
and preserve OS permissions. Fuel alone cannot interrupt a blocking subprocess
or its descendants. These are requirements for later phases, not current APIs.
