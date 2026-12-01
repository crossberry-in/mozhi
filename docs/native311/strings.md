# Mozhi 3.11.0 — Strings and Unicode

Status: experimental native profile; unsupported features are explicitly labeled.

UTF-8 quoted literals use single or double quotes. Supported escapes: newline,
carriage return, tab, backslash and either quote. Unicode identifiers, string
concatenation/indexing/interpolation and dynamic strings are not yet supported.
String handles are bounded immutable module-pool indices, not host pointers.
Maximum literal size is 64 KiB and total literal storage is 1 MiB.

Example:
```mozhi
echo("தமிழ்") echo("" or false)
```

Expected output:
```text
தமிழ்
false
```
