# Mozhi 3.11.0 — Errors and limitations

Status: experimental native profile; unsupported features are explicitly labeled.

Commands return 0 on success and 1 on ordinary failure. --json before a command
requests a JSON error envelope. Syntax errors have SRC001/byte offsets; semantic
errors use SRC002, verifier MIR001, format MZX001 and native/runtime JIT/RT codes.
Complete file/line/column diagnostics are not implemented. Division by zero,
invalid UTF-8, malformed MIR, unsupported syntax and exhausted quotas fail.
Program stdout is buffered; a failing run discards buffered output. There is no
language try/catch/throw/result type in this native profile.

Example:
```mozhi
echo(true or (1/0>0))
```

Expected output:
```text
true
```
