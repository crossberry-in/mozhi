# Mozhi 3.11.0 — Getting started (beginner)

Status: experimental native profile; unsupported features are explicitly labeled.

Create main.mz with the example below, then `mz run main.mz`.
`mz build main.mz -o hello.mzx` creates bounded typed MIR, not an OS executable.
`mz run hello.mzx` runs it. `mz check main.mz` checks without execution.
No host compiler/Node is needed for these commands after installation.

Example:
```mozhi
echo("வணக்கம்") echo(6*7)
```

Expected output:
```text
வணக்கம்
42
```
