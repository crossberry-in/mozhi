# Mozhi 3.11.0 — Variables, constants and scopes

Status: experimental native scalar profile; unsupported features are explicit.

## Declare, set and update

- `let score = 10` declares an initialized mutable local variable.
- `score = 12` assigns an existing binding. With no existing binding, plain
  assignment introduces a local: `count = 0`.
- `score += 3` updates the same binding. `-=`, `*=`, `/=` and `%=` also work;
  arithmetic restrictions still apply (for example, no float remainder).
- `const limit = 20` declares a binding that cannot be reassigned.
- There is no separate `set` or `var` keyword, and no uninitialized `let score`.
- `=` assigns; `==` compares equality. Use `echo(score)` to print one value.

Example:
```mozhi
let score = 10
score = 12
score += 3
const bonus = 2
count = 1
let enabled = true
let message = "score"
echo(message)
echo(score + bonus)
echo(count)
echo(enabled)
```

Expected output:
```text
score
17
1
true
```

## Scope and types

Blocks have lexical scope. Inner declarations can shadow outer names; an
assignment to a visible outer binding updates it. Duplicate declarations in the
same scope and reads without a definitely initialized value are errors. Named
functions do not capture top-level variables: pass values as numeric arguments.

A binding's static scalar type cannot change: `let x = 1; x = true` is rejected.
Number can hold either i64 or float; overflow may promote an integer to float.
`const x = 1; x = 2` is rejected. A constant need not be written in uppercase.
String values are immutable literal handles, not dynamically concatenated text.

Example:
```mozhi
let x = 1
{
    let x = 2
    echo(x)
}
x += 3
echo(x)
```

Expected output:
```text
2
4
```

Save either example as `h.mz`. Run `mz run h.mz`, or build with `mz build h.mz`
then run `mz run h.mzx`. Use `--standalone -o h` when you need direct `./h`.
