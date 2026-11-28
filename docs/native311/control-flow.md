# Mozhi 3.11.0 — Control flow (intermediate)

Status: experimental native profile; unsupported features are explicitly labeled.

if/else-if/else and while use truthiness; and/or (also &&/||) short circuit.
break and continue require a loop. Else-if matches the established Mozhi syntax;
chains/nested statements are bounded to prevent parser stack exhaustion.
C-style `for init; condition; increment { ... }` is supported. The initializer is
loop-local unless assigning an existing variable; continue executes the increment,
break exits immediately. Clauses may be omitted. In this typed native profile the
condition must be Bool (or omitted); use a comparison, not a numeric truthy value.
This explicit restriction avoids adopting the legacy C loop's inconsistent
float/string truthiness. For-in, range objects and match remain unsupported.

Example:
```mozhi
x=0 sum=0 while x<5 {x+=1 if x==2 {continue} sum+=x} echo(sum) echo(false and (1/0>0))
```

Expected output:
```text
13
false
```

C-style loop example:
```mozhi
total=0 for i=0; i<5; i+=1 {if i==2 {continue} total+=i} echo(total)
```

Expected output:
```text
8
```
