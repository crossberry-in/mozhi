# Mozhi 3.11.0 — Language syntax

Status: experimental native scalar profile, not full 3.10 language parity.

Save the example as `h.mz`, then run `mz run h.mz`. To keep a compiled artifact,
use `mz build h.mz` and `mz run h.mzx`. For direct `./h` execution, use
`mz build h.mz --standalone -o h`. An `.mzx` file is not a Linux executable.

## Supported syntax

| Feature | Syntax / restriction |
| --- | --- |
| Output | `echo(value)` or `print(value)`, exactly one argument per call |
| Mutable variable | `let count = 0` |
| Assignment / implicit local | `count = 3`; an unbound name introduces a local |
| Constant binding | `const limit = 5`; cannot reassign |
| Update | `count += 1`, `-=`, `*=`, `/=`, `%=` |
| Scalars | Number (i64/float), Bool (`true`/`false`), immutable UTF-8 literal String |
| Function | `fn add(a, b) { return a + b }`; Number parameters/results only |
| Branch | `if test { ... } else if test { ... } else { ... }` |
| Loop | `while test { ... }`; `for i=0; i<5; i+=1 { ... }` |
| Loop control | `break`, `continue` inside loops |
| Logical operations | `and` / `or` (also `&&` / `||`), `not` / `!` for Bool |
| Comments | `# comment` or `// comment`, through end of line |

Braces delimit lexical scopes. Semicolons are optional except the two clause
separators in C-style `for`. Identifiers are ASCII; string literals can contain
Unicode. No `var`/`set` declaration keyword or required type annotation exists in
this profile: use `let`, `const` or plain `=`. See [variables](variables.md),
[functions](functions.md), [types](types.md) and [control flow](control-flow.md).

Example:
```mozhi
# h.mz: variables, a function, a loop and output
fn add(a, b) {
    return a + b
}

const step = 2
let total = 0
for i = 0; i < 3; i += 1 {
    total = add(total, step)
}

echo("hello world")
echo(total)
```

Expected output:
```text
hello world
6
```

This native profile does **not** implement imports, arrays/maps, objects,
closures, default arguments, string concatenation/interpolation, null or the
3.10 web/package APIs. Functions cannot return Bool/String. Unsupported syntax
fails rather than invoking a legacy interpreter. Use the separately documented
3.10 CLI when an application depends on those features.
