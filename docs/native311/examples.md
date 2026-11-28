# Mozhi 3.11.0 — Runnable examples

Status: experimental native profile; unsupported features are explicitly labeled.

Beginner: echo and arithmetic. Intermediate: branch chain and loops. Advanced:
numeric recursion, MIR-only compilation and retained JIT code. To build these,
save as example.mz then mz build example.mz -o example.mzx and mz run example.mzx.
For host standalone use mz build example.mz --standalone -o example; this is JIT,
not AOT. All fenced mozhi examples in these docs are executed by the docs tests.

Example:
```mozhi
fn classify(n){if n<0{return -1} else if n==0{return 0} else{return 1}} echo(classify(-5)) echo(classify(0)) echo(classify(8))
```

Expected output:
```text
-1
0
1
```
