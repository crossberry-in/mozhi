/*
 * Mozhi Assembly Optimized Hot Path Functions (aarch64 / arm64)
 *
 * Hand-written AAPCS64 assembly mirroring native/fast_ops.S for ARM64
 * (Linux arm64 and macOS arm64). Selected by the Makefile on aarch64;
 * other architectures use fast_ops_portable.c. See include/fast_ops.h.
 *
 * Overflow detection uses the smulh/mul pair: the 128-bit signed product's
 * high half must equal the sign extension of the low half.
 */

.text

/* int64_t fast_int_add(int64_t a, int64_t b) */
.globl fast_int_add
.type   fast_int_add, @function
fast_int_add:
    add     x0, x0, x1
    ret
.size fast_int_add, . - fast_int_add

/* int64_t fast_int_mul(int64_t a, int64_t b) */
.globl fast_int_mul
.type   fast_int_mul, @function
fast_int_mul:
    mul     x0, x0, x1
    ret
.size fast_int_mul, . - fast_int_mul

/* int64_t fast_int_sub(int64_t a, int64_t b) */
.globl fast_int_sub
.type   fast_int_sub, @function
fast_int_sub:
    sub     x0, x0, x1
    ret
.size fast_int_sub, . - fast_int_sub

/* int64_t fast_int_div(int64_t a, int64_t b) — 0 on divide by zero */
.globl fast_int_div
.type   fast_int_div, @function
fast_int_div:
    cbz     x1, .Ldiv_zero
    sdiv    x0, x0, x1
    ret
.Ldiv_zero:
    mov     x0, #0
    ret
.size fast_int_div, . - fast_int_div

/* int64_t fast_int_mod(int64_t a, int64_t b) — 0 on divide by zero */
.globl fast_int_mod
.type   fast_int_mod, @function
fast_int_mod:
    cbz     x1, .Lmod_zero
    sdiv    x9, x0, x1
    msub    x0, x9, x1, x0       /* x0 = x0 - (x0/x1)*x1 */
    ret
.Lmod_zero:
    mov     x0, #0
    ret
.size fast_int_mod, . - fast_int_mod

/* int64_t fast_int_eq(int64_t a, int64_t b) */
.globl fast_int_eq
.type   fast_int_eq, @function
fast_int_eq:
    cmp     x0, x1
    cset    x0, eq
    ret
.size fast_int_eq, . - fast_int_eq

/* int64_t fast_int_lt(int64_t a, int64_t b) */
.globl fast_int_lt
.type   fast_int_lt, @function
fast_int_lt:
    cmp     x0, x1
    cset    x0, lt
    ret
.size fast_int_lt, . - fast_int_lt

/* int64_t fast_int_gt(int64_t a, int64_t b) */
.globl fast_int_gt
.type   fast_int_gt, @function
fast_int_gt:
    cmp     x0, x1
    cset    x0, gt
    ret
.size fast_int_gt, . - fast_int_gt

/* int64_t fast_string_eq(const char* a, const char* b) */
.globl fast_string_eq
.type   fast_string_eq, @function
fast_string_eq:
    ldrb    w9, [x0]
    ldrb    w10, [x1]
    cmp     w9, w10
    b.ne    .Lstr_ne
    cbz     w9, .Lstr_eq
    add     x0, x0, #1
    add     x1, x1, #1
    b       fast_string_eq
.Lstr_eq:
    mov     x0, #1
    ret
.Lstr_ne:
    mov     x0, #0
    ret
.size fast_string_eq, . - fast_string_eq

/* int64_t fast_pow(int64_t base, int64_t exp) — exp >= 0, wraps on overflow */
.globl fast_pow
.type   fast_pow, @function
fast_pow:
    mov     x9, #1               /* result */
    mov     x10, x0              /* base */
    mov     x11, x1              /* exp */
    cbz     x11, .Lpow_done
.Lpow_loop:
    tbz     x11, #0, .Lpow_even
    mul     x9, x9, x10
.Lpow_even:
    lsr     x11, x11, #1
    cbz     x11, .Lpow_done      /* skip the final square, mirroring fast_pow_ov */
    mul     x10, x10, x10
    b       .Lpow_loop
.Lpow_done:
    mov     x0, x9
    ret
.size fast_pow, . - fast_pow

/* int64_t fast_pow_ov(int64_t base, int64_t exp, int64_t* out)
 * x0 = base, x1 = exp (>= 0), x2 = out pointer (may be NULL)
 * returns 0 when *out holds the exact result, 1 on int64 overflow. */
.globl fast_pow_ov
.type   fast_pow_ov, @function
fast_pow_ov:
    mov     x9, #1               /* result */
    mov     x10, x0              /* base (mutated) */
    mov     x11, x1              /* exp (mutated) */
    mov     x12, #0              /* overflow flag */
    cbz     x11, .Lpov_store
.Lpov_loop:
    tbz     x11, #0, .Lpov_square
    mul     x13, x9, x10         /* low half */
    smulh   x14, x9, x10         /* high half */
    asr     x15, x13, #63
    cmp     x14, x15
    b.ne    .Lpov_ovfl
    mov     x9, x13
.Lpov_square:
    lsr     x11, x11, #1
    cbz     x11, .Lpov_exact     /* exp exhausted: skip the final square */
    mul     x13, x10, x10
    smulh   x14, x10, x10
    asr     x15, x13, #63
    cmp     x14, x15
    b.ne    .Lpov_ovfl
    mov     x10, x13
    b       .Lpov_loop
.Lpov_exact:
    mov     x12, #0
    b       .Lpov_store
.Lpov_ovfl:
    mov     x12, #1              /* overflow: *out untouched */
.Lpov_store:
    cbz     x2, .Lpov_noout
    str     x9, [x2]
.Lpov_noout:
    mov     x0, x12
    ret
.size fast_pow_ov, . - fast_pow_ov

.section .note.GNU-stack,"",@progbits
