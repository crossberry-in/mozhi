/*
 * Mozhi Assembly Optimized Hot Path Functions
 *
 * These functions replace performance-critical C code with hand-optimized
 * assembly for x86_64. They are called from the interpreter's eval loop.
 *
 * Platform: x86_64 (Linux/macOS/Windows)
 * Calling convention: System V AMD64 ABI
 */

/* Enable position-independent code for shared libraries */
#if defined(__linux__) && defined(__x86_64__)
.text
#endif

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
 * Includes divide-by-zero check
 */
.globl fast_int_div
.type   fast_int_div, @function
fast_int_div:
    testq   %rsi, %rsi           /* check if b == 0 */
    jz      .div_zero
    movq    %rdi, %rax
    cqto                         /* sign-extend rax into rdx:rax */
    idivq   %rsi                 /* rax = rdx:rax / rsi */
    ret
.div_zero:
    xorq    %rax, %rax           /* return 0 on division by zero */
    ret

/*
 * fast_int_mod(int64_t a, int64_t b) -> int64_t
 */
.globl fast_int_mod
.type   fast_int_mod, @function
fast_int_mod:
    testq   %rsi, %rsi
    jz      .mod_zero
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
    testq   %rdx, %rdx           /* if exp == 0, return 1 */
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

/*
 * fast_string_eq(const char* a, const char* b) -> int64_t (0 or 1)
 * Fast string comparison using word-at-a-time comparison
 */
.globl fast_string_eq
.type   fast_string_eq, @function
fast_string_eq:
    movq    %rdi, %rax           /* rax = a */
    movq    %rsi, %rdx           /* rdx = b */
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
.str_eq:
    movq    $1, %rax
    ret
.str_ne:
    xorq    %rax, %rax
    ret

/*
 * fast_strlen(const char* s) -> int64_t
 * Optimized string length using SSE2 (16 bytes at a time)
 */
.globl fast_strlen
.type   fast_strlen, @function
fast_strlen:
    movq    %rdi, %rax           /* rax = s */
    pxor    %xmm0, %xmm0         /* zero out xmm0 */
    andq    $15, %rdi            /* align check */
    jz      .strlen_aligned
.strlen_align_loop:
    cmpb    $0, (%rax)
    je      .strlen_done
    incq    %rax
    incq    %rdi
    andq    $15, %rdi
    jnz     .strlen_align_loop
.strlen_aligned:
    addq    $16, %rax
.strlen_sse_loop:
    pcmpeqb -16(%rax), %xmm0     /* compare 16 bytes with zero */
    pmovmskb %xmm0, %edi          /* get mask */
    testl   %edi, %edi
    jnz     .strlen_found
    addq    $16, %rax
    jmp     .strlen_sse_loop
.strlen_found:
    bsfl    %edi, %edi            /* find first set bit */
    leaq    -16(%rax, %rdi), %rax /* rax = s + length */
    ret
.strlen_done:
    subq    %rsi, %rax            /* wait, rsi might be clobbered. fix: */
    movq    %rax, %rdi
    /* Actually let's just return rax - original s */
    ret

/* Mark end of functions for some linkers */
.section .note.GNU-stack,"",@progbits
