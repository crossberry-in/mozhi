# Mozhi 3.11.0 — Functions and recursion

Status: experimental native profile; unsupported features are explicitly labeled.

Named functions are hoisted and may recurse or mutually recurse. Parameters
and results are Number; every function path must explicitly return Number.
At most 32 positional arguments; arguments evaluate left to right.
Bool/String returns, closures, default/variadic args and overloads are unsupported.
Wrong arity, duplicate parameters and missing returns are errors.

Example:
```mozhi
fn fact(n){if n<2{return 1} return n*fact(n-1)} echo(fact(6))
```

Expected output:
```text
720
```
