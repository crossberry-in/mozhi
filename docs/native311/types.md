# Mozhi 3.11.0 — Types and arithmetic

Status: experimental native profile; unsupported features are explicitly labeled.

Number is tagged i64/binary64, Bool is boolean, String is an immutable literal.
No explicit type annotations/casts/generics in the native profile. Integer overflow
promotes to float. Integer division truncates toward zero, remainder follows the
left operand. Zero division is an error; float remainder is unsupported.
Exact integers above 2^53 remain exact until promotion. MIN/-1 division promotes;
MIN%-1 is zero. !/not require Bool. Conditions/logical operators use truthiness (zero/false/empty
string are false).

Example:
```mozhi
echo(9007199254740993-0) echo(-7/3) echo(-7%3) echo(not false)
```

Expected output:
```text
9007199254740993
-2
-1
true
```
