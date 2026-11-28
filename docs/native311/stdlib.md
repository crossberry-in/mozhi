# Mozhi 3.11.0 — Standard library status

Status: experimental native profile; unsupported features are explicitly labeled.

Only single-argument echo/print are native intrinsics, emitting scalar values
with newline and legacy float formatting. They require stdout capability.
stdin, fs, time/system, network, collection/string APIs are not yet native.
Existing 3.10 standard library modules are not silently imported or emulated.

Example:
```mozhi
echo(42) print(false)
```

Expected output:
```text
42
false
```
