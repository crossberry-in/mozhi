# Mozhi 3.11.0 — Language syntax

Status: experimental native profile; unsupported features are explicitly labeled.

Experimental executable profile: scalar numbers, Bool, immutable UTF-8 string
literals, local bindings, named numeric functions, if/else-if/else while and C-style for (Bool conditions).
Braces delimit blocks; semicolons are optional; # and // comments end at newline.
ASCII identifiers; Unicode string literals; no null, arrays or interpolation yet.
Unsupported syntax fails rather than invoking a legacy interpreter.

Example:
```mozhi
let x=5 if x<0 {echo(0)} else if x==5 {echo(5)} else {echo(1)}
```

Expected output:
```text
5
```
