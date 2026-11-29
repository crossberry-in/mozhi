# Mozhi 3.11.0 — Runnable examples

Status: experimental native scalar profile; unsupported features are explicit.

Save any example below as `h.mz`. Each has its expected stdout immediately below.
All fenced Mozhi examples in this manual are tested as source and MZX at O0/O1.

```sh
mz run h.mz
mz build h.mz             # creates h.mzx, not an OS executable
mz run h.mzx
mz build h.mz --standalone -o h
./h                      # host executable with embedded lazy JIT, NOT AOT
```

## Variables and arithmetic

```mozhi
const step = 3
let total = 1
total += step
echo("total")
echo(total)
```

Expected output:
```text
total
4
```

## Functions and loops

```mozhi
fn square(n) {
    return n * n
}
let total = 0
for i = 1; i <= 3; i += 1 {
    total += square(i)
}
echo(total)
```

Expected output:
```text
14
```

## Branches and numeric returns

```mozhi
fn classify(n) {
    if n < 0 {
        return -1
    } else if n == 0 {
        return 0
    } else {
        return 1
    }
}
echo(classify(-5))
echo(classify(0))
echo(classify(8))
```

Expected output:
```text
-1
0
1
```

For recursion see [functions](functions.md); for assignment/scope see
[variables](variables.md). No imports, default/string function parameters,
arrays or web APIs are implied. Use one argument per `echo`/`print` call.
