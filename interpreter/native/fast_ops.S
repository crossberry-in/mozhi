/*
 * Mozhi Assembly Optimized Hot Path Functions
 *
 * These leaf functions implement the interpreter's comparison and
 * arithmetic primitives in hand-written assembly. They are called from
 * the eval loop through include/fast_ops.h, which falls back to
 * equivalent C implementations on platforms without a SysV backend.
 *
 * Semantics contract (must match include/fast_ops.h fallbacks):
 *   - add/sub/mul wrap modulo 2^64 (two's complement). Overflow
 *     promotion stays the CALLER's job (__builtin_*_overflow in the
 *     interpreter arithmetic paths) — these primitives are wrap-only.
 *   - div/mod return 0 on division by zero; the interpreter never calls
 *     them without checking the divisor first (RUNTIME002 path).
 *   - comparisons return 0/1.
 *
 * Platform: x86_64 and AArch64 on Linux (System V ABI, ELF). macOS uses
 * different assembler directives and Windows a different ABI; both compile
 * this file to nothing and use the C fallbacks in fast_ops.h instead.
 */

#if defined(__x86_64__) && defined(__linux__) && !defined(_WIN32)
.text

/*
 * fast_int_add(int64_t a, int64_t b) -> int64_t
 * Optimized integer addition — single instruction, no function call overhead
 */
.globl fast_int_add
.type   fast_int_add, @function
fast_int_add:
    leaq    (%rdi, %rsi), %rax   /* rax = rdi + rsi in one instruction */
    ret

/*
 * fast_int_mul(int64_t a, int64_t b) -> int64_t
 * Optimized integer multiplication
 */
.globl fast_int_mul
.type   fast_int_mul, @function
fast_int_mul:
    movq    %rdi, %rax           /* rax = a */
    imulq   %rsi, %rax           /* rax = a * b */
    ret

/*
 * fast_int_sub(int64_t a, int64_t b) -> int64_t
 */
.globl fast_int_sub
.type   fast_int_sub, @function
fast_int_sub:
    movq    %rdi, %rax
    subq    %rsi, %rax
    ret

/*
 * fast_int_div(int64_t a, int64_t b) -> int64_t
 * Returns 0 for division by zero AND for INT64_MIN / -1 (the hardware
 * idiv traps on that operand pair; the C fallback in fast_ops.h defines
 * the 0 contract and the interpreter checks the divisor first anyway).
 */
.globl fast_int_div
.type   fast_int_div, @function
fast_int_div:
    testq   %rsi, %rsi           /* check if b == 0 */
    jz      .div_zero
    cmpq    $-1, %rsi
    jne     .div_normal
    movq    $0x8000000000000000, %rax
    cmpq    %rax, %rdi
    je      .div_zero            /* INT64_MIN / -1 would trap */
.div_normal:
    movq    %rdi, %rax
    cqto                         /* sign-extend rax into rdx:rax */
    idivq   %rsi                 /* rax = rdx:rax / rsi */
    ret
.div_zero:
    xorq    %rax, %rax           /* return 0 on degenerate division */
    ret

/*
 * fast_int_mod(int64_t a, int64_t b) -> int64_t
 * Same degenerate-input contract as fast_int_div.
 */
.globl fast_int_mod
.type   fast_int_mod, @function
fast_int_mod:
    testq   %rsi, %rsi
    jz      .mod_zero
    cmpq    $-1, %rsi
    jne     .mod_normal
    movq    $0x8000000000000000, %rax
    cmpq    %rax, %rdi
    je      .mod_zero            /* INT64_MIN % -1 would trap */
.mod_normal:
    movq    %rdi, %rax
    cqto
    idivq   %rsi
    movq    %rdx, %rax           /* remainder is in rdx */
    ret
.mod_zero:
    xorq    %rax, %rax
    ret

/*
 * fast_int_eq(int64_t a, int64_t b) -> int64_t (0 or 1)
 * Comparison using XOR — fastest way to check equality
 */
.globl fast_int_eq
.type   fast_int_eq, @function
fast_int_eq:
    xorq    %rdi, %rsi           /* if equal, result is 0 */
    sete    %al                  /* set al = 1 if zero flag set */
    movzx   %al, %rax
    ret

/*
 * fast_int_lt(int64_t a, int64_t b) -> int64_t (0 or 1)
 */
.globl fast_int_lt
.type   fast_int_lt, @function
fast_int_lt:
    cmpq    %rsi, %rdi
    setl    %al
    movzx   %al, %rax
    ret

/*
 * fast_int_le(int64_t a, int64_t b) -> int64_t (0 or 1)
 */
.globl fast_int_le
.type   fast_int_le, @function
fast_int_le:
    cmpq    %rsi, %rdi
    setle   %al
    movzx   %al, %rax
    ret

/*
 * fast_int_gt(int64_t a, int64_t b) -> int64_t (0 or 1)
 */
.globl fast_int_gt
.type   fast_int_gt, @function
fast_int_gt:
    cmpq    %rsi, %rdi
    setg    %al
    movzx   %al, %rax
    ret

/*
 * fast_int_ge(int64_t a, int64_t b) -> int64_t (0 or 1)
 */
.globl fast_int_ge
.type   fast_int_ge, @function
fast_int_ge:
    cmpq    %rsi, %rdi
    setge   %al
    movzx   %al, %rax
    ret

/*
 * fast_int_ne(int64_t a, int64_t b) -> int64_t (0 or 1)
 */
.globl fast_int_ne
.type   fast_int_ne, @function
fast_int_ne:
    xorq    %rdi, %rsi
    setne   %al
    movzx   %al, %rax
    ret

/*
 * fast_pow(int64_t base, int64_t exp) -> int64_t
 * Optimized exponentiation using exponentiation by squaring
 * This is much faster than a simple loop for large exponents
 */
.globl fast_pow
.type   fast_pow, @function
fast_pow:
    movq    $1, %rax             /* result = 1 */
    movq    %rdi, %rcx           /* rcx = base */
    movq    %rsi, %rdx           /* rdx = exp */
    testq   %rdx, %rdx           /* exp == 0 -> 1; exp < 0 -> 0 (contract) */
    js      .pow_zero
    jz      .pow_done
.pow_loop:
    testq   $1, %rdx             /* if exp is odd */
    jz      .pow_even
    imulq   %rcx, %rax           /* result *= base */
.pow_even:
    imulq   %rcx, %rcx           /* base = base * base */
    shrq    $1, %rdx             /* exp = exp >> 1 */
    testq   %rdx, %rdx
    jnz     .pow_loop
.pow_done:
    ret
.pow_zero:
    xorq    %rax, %rax
    ret

/*
 * fast_string_eq(const char* a, const char* b) -> int64_t (0 or 1)
 * Byte-at-a-time comparison. The interpreter resolves most name lookups
 * through interned pointers, so this primitive is only reached for
 * runtime-generated names; libc strcmp stays available as well.
 */
.globl fast_string_eq
.type   fast_string_eq, @function
fast_string_eq:
    /* NULL-safe: either pointer NULL -> 0 unless both are NULL-adjacent
     * equal pointers (handled by the caller for the a == b case in C). */
    testq   %rdi, %rdi
    jz      .str_null_a
    testq   %rsi, %rsi
    jz      .str_ne
    movq    %rdi, %rax
    movq    %rsi, %rdx
.str_loop:
    movzbq  (%rax), %rcx        /* load byte from a */
    movzbq  (%rdx), %r8          /* load byte from b */
    cmpq    %r8, %rcx            /* compare bytes */
    jne     .str_ne              /* not equal */
    testq   %rcx, %rcx           /* check if end of string */
    jz      .str_eq              /* equal (both null) */
    incq    %rax
    incq    %rdx
    jmp     .str_loop
.str_null_a:
    testq   %rsi, %rsi
    jz      .str_eq              /* both NULL -> equal */
    jmp     .str_ne
.str_eq:
    movq    $1, %rax
    ret
.str_ne:
    xorq    %rax, %rax
    ret

/*
 * int64_t fast_pow_ov(int64_t base, int64_t exp, int64_t* out)
 * rdi = base, rsi = exp (>= 0), rdx = out pointer (may be NULL).
 * Returns 0 when *out holds the exact result, 1 on int64 overflow
 * (imulq sets OF on signed overflow; jo records it). exp == 0 returns 1.
 */
.globl fast_pow_ov
.type   fast_pow_ov, @function
fast_pow_ov:
    movq    $1, %rax            /* result */
    movq    %rdi, %rcx          /* base (mutated by squaring) */
    movq    %rsi, %r8           /* exp (mutated by shifting) */
    testq   %r8, %r8
    jz      .Lpov_done
.Lpov_loop:
    testq   $1, %r8             /* odd bit: result *= base */
    jz      .Lpov_square
    imulq   %rcx, %rax
    jo      .Lpov_ovfl
.Lpov_square:
    shrq    $1, %r8
    jz      .Lpov_exact         /* exp exhausted: skip the final square */
    imulq   %rcx, %rcx          /* base = base * base */
    jo      .Lpov_ovfl
    jmp     .Lpov_loop
.Lpov_exact:
    xorl    %r9d, %r9d          /* overflow flag = 0 */
    jmp     .Lpov_store
.Lpov_done:
    xorl    %r9d, %r9d
    jmp     .Lpov_store
.Lpov_ovfl:
    movl    $1, %r9d            /* overflow: *out untouched */
.Lpov_store:
    testq   %rdx, %rdx
    jz      .Lpov_noout
    movq    %rax, (%rdx)
.Lpov_noout:
    movq    %r9, %rax
    ret
.size fast_pow_ov, . - fast_pow_ov

#elif defined(__aarch64__) && defined(__linux__) && !defined(_WIN32)
.text

/*
 * AArch64 (System V) implementations. Same semantics contract as the
 * x86_64 section above. Ubuntu ARM64 CI exercises this backend.
 */

.globl fast_int_add
.type   fast_int_add, @function
fast_int_add:
    add     x0, x0, x1
    ret

.globl fast_int_sub
.type   fast_int_sub, @function
fast_int_sub:
    sub     x0, x0, x1
    ret

.globl fast_int_mul
.type   fast_int_mul, @function
fast_int_mul:
    mul     x0, x0, x1
    ret

.globl fast_int_div
.type   fast_int_div, @function
fast_int_div:
    cbz     x1, .Ldiv_zero
    mov     x2, #0x8000000000000000
    cmp     x1, #-1
    b.ne    .Ldiv_normal
    cmp     x0, x2
    b.eq    .Ldiv_zero           /* INT64_MIN / -1: defined as 0 */
.Ldiv_normal:
    sdiv    x0, x0, x1
    ret
.Ldiv_zero:
    mov     x0, #0
    ret

.globl fast_int_mod
.type   fast_int_mod, @function
fast_int_mod:
    cbz     x1, .Lmod_zero
    sdiv    x2, x0, x1
    msub    x0, x2, x1, x0
    ret
.Lmod_zero:
    mov     x0, #0
    ret

.globl fast_int_eq
.type   fast_int_eq, @function
fast_int_eq:
    cmp     x0, x1
    cset    x0, eq
    ret

.globl fast_int_ne
.type   fast_int_ne, @function
fast_int_ne:
    cmp     x0, x1
    cset    x0, ne
    ret

.globl fast_int_lt
.type   fast_int_lt, @function
fast_int_lt:
    cmp     x0, x1
    cset    x0, lt
    ret

.globl fast_int_le
.type   fast_int_le, @function
fast_int_le:
    cmp     x0, x1
    cset    x0, le
    ret

.globl fast_int_gt
.type   fast_int_gt, @function
fast_int_gt:
    cmp     x0, x1
    cset    x0, gt
    ret

.globl fast_int_ge
.type   fast_int_ge, @function
fast_int_ge:
    cmp     x0, x1
    cset    x0, ge
    ret

.globl fast_pow
.type   fast_pow, @function
fast_pow:
    mov     x2, #1               /* result = 1 */
    mov     x3, x0               /* x3 = base */
    mov     x4, x1               /* x4 = exp */
    tbnz    x4, #63, .Lpow_zero  /* exp < 0 -> 0 (contract) */
    cbz     x4, .Lpow_done
.Lpow_loop:
    tbz     x4, #0, .Lpow_even
    mul     x2, x2, x3           /* result *= base (odd bit) */
.Lpow_even:
    mul     x3, x3, x3           /* base = base * base */
    lsr     x4, x4, #1
    cbnz    x4, .Lpow_loop
.Lpow_done:
    mov     x0, x2
    ret
.Lpow_zero:
    mov     x0, #0
    ret

.globl fast_string_eq
.type   fast_string_eq, @function
fast_string_eq:
    cbz     x0, .Lstr_null_a
    cbz     x1, .Lstr_ne
    mov     x2, x0
    mov     x3, x1
.Lstr_loop:
    ldrb    w4, [x2], #1
    ldrb    w5, [x3], #1
    cmp     w4, w5
    b.ne    .Lstr_ne
    cbz     w4, .Lstr_eq
    b       .Lstr_loop
.Lstr_null_a:
    cbz     x1, .Lstr_eq
    b       .Lstr_ne
.Lstr_eq:
    mov     x0, #1
    ret
.Lstr_ne:
    mov     x0, #0
    ret


/*
 * int64_t fast_pow_ov(int64_t base, int64_t exp, int64_t* out)
 * x0 = base, x1 = exp (>= 0), x2 = out pointer (may be NULL).
 * Overflow detection uses the smulh/mul pair: the 128-bit signed product's
 * high half must equal the sign extension of the low half.
 * Returns 0 when *out holds the exact result, 1 on int64 overflow.
 */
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

#endif /* arch/OS gate */

/* Mark end of functions for some linkers (.note.GNU-stack exists only on
   ELF targets; Mach-O and COFF assemblers reject the directive). */
#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
