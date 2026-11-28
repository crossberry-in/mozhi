# Mozhi 3.11.0 — Variables, constants and scopes

Status: experimental native profile; unsupported features are explicitly labeled.

let introduces a mutable local, const prohibits reassignment. Plain assignment
can introduce a local. Blocks are lexical scopes; duplicate declarations and
reads without a definitely initialized value are errors. Static scalar type
cannot change (Number can hold either i64 or float). No captured mutable globals.
Error examples: const x=1; x=2 and let x=1; x=true are rejected.

Example:
```mozhi
let x=1 {let x=2 echo(x)} x+=3 echo(x)
```

Expected output:
```text
2
4
```
