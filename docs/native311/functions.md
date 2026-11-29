# Mozhi 3.11.0 — Functions and recursion

Status: experimental native scalar profile; unsupported features are explicit.

## Define and call a function

Use `fn name(parameter, ...) { ... }`, then call it as `name(value, ...)`.
Parameters and results are Number; every function path must explicitly
`return` a Number. Use local `let`/`const` bindings as needed. Named functions
are top-level and hoisted, so a call may precede the definition. They do not
capture top-level variables: pass those values as arguments.

Example:
```mozhi
fn add(a, b) {
    let result = a + b
    return result
}

fn absolute(n) {
    if n < 0 {
        return -n
    } else {
        return n
    }
}

let total = add(20, 22)
echo(total)
echo(absolute(-7))
```

Expected output:
```text
42
7
```

## Recursion

Named functions may recurse or mutually recurse. Deep recursion can exhaust
runtime limits; do not treat fuel as a wall-clock timeout or a sandbox.

Example:
```mozhi
fn fact(n) {
    if n < 2 {
        return 1
    }
    return n * fact(n - 1)
}
echo(fact(6))
```

Expected output:
```text
720
```

At most 32 positional arguments are supported; arguments evaluate left to right.
Wrong arity, duplicate parameters and missing returns are errors. Bool/String
parameters or returns, nested functions/closures, default/variadic arguments,
overloads and user type annotations are unsupported. In particular, the 3.10
example `fn greet(name = "world")` is not supported by this profile. Print a
string literal directly instead. `echo(value)` / `print(value)` take one argument;
use separate calls for a label and a number, not `echo("result: ", total)`.

Save an example as `h.mz`, then `mz run h.mz`. `mz build h.mz` creates `h.mzx`
for `mz run h.mzx`; `mz build h.mz --standalone -o h` creates direct `./h`.
