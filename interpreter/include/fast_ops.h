#ifndef FAST_OPS_H
#define FAST_OPS_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* ---- Assembly hot-op primitives (v3.13 performance) ----
 *
 * native/fast_ops.S provides hand-written leaf primitives for the
 * interpreter's integer arithmetic and comparisons on x86_64 and
 * AArch64 Linux. This header routes call sites to the assembly when a
 * backend was compiled in (MZ_ASM_OPS 1) and to equivalent static
 * inline C otherwise, so every call site compiles on all platforms.
 *
 * Semantics contract (assembly must match the C fallbacks exactly):
 *   - add/sub/mul WRAP modulo 2^64. Overflow promotion (int64 -> float)
 *     is the CALLER's job via __builtin_*_overflow before calling these.
 *   - div/mod return 0 when the divisor is zero; the interpreter checks
 *     the divisor first and reports RUNTIME002 instead of calling.
 *   - comparisons return exactly 0 or 1.
 *
 * Build knobs:
 *   - default: assembly is used on x86_64/AArch64 Linux.
 *   - MZ_NO_ASM_OPS=1 (make flag): force the C fallbacks everywhere.
 */

#if (defined(__x86_64__) || defined(__aarch64__)) && defined(__linux__) && \
    !defined(_WIN32) && !defined(MZ_NO_ASM_OPS)

#define MZ_ASM_OPS 1

/* Implemented in native/fast_ops.S. */
int64_t fast_int_add(int64_t a, int64_t b);
int64_t fast_int_sub(int64_t a, int64_t b);
int64_t fast_int_mul(int64_t a, int64_t b);
int64_t fast_int_div(int64_t a, int64_t b);
int64_t fast_int_mod(int64_t a, int64_t b);
int64_t fast_int_eq(int64_t a, int64_t b);
int64_t fast_int_ne(int64_t a, int64_t b);
int64_t fast_int_lt(int64_t a, int64_t b);
int64_t fast_int_le(int64_t a, int64_t b);
int64_t fast_int_gt(int64_t a, int64_t b);
int64_t fast_int_ge(int64_t a, int64_t b);
int64_t fast_pow(int64_t base, int64_t exp);
int64_t fast_string_eq(const char* a, const char* b);

#else

#define MZ_ASM_OPS 0

/* Portable fallbacks with the same wrap/compare contract. Signed
 * arithmetic goes through uint64_t because signed overflow would be
 * undefined behavior in C; the unsigned -> int64 conversion wraps the
 * same way the assembly does on every two's-complement target. */
static inline int64_t mz_wrap_add(int64_t a, int64_t b) {
    return (int64_t)((uint64_t)a + (uint64_t)b);
}
static inline int64_t mz_wrap_sub(int64_t a, int64_t b) {
    return (int64_t)((uint64_t)a - (uint64_t)b);
}
static inline int64_t mz_wrap_mul(int64_t a, int64_t b) {
    return (int64_t)((uint64_t)a * (uint64_t)b);
}
static inline int64_t fast_int_add(int64_t a, int64_t b) { return mz_wrap_add(a, b); }
static inline int64_t fast_int_sub(int64_t a, int64_t b) { return mz_wrap_sub(a, b); }
static inline int64_t fast_int_mul(int64_t a, int64_t b) { return mz_wrap_mul(a, b); }
static inline int64_t fast_int_div(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1)) return 0;
    return a / b;
}
static inline int64_t fast_int_mod(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1)) return 0;
    return a % b;
}
static inline int64_t fast_int_eq(int64_t a, int64_t b) { return a == b; }
static inline int64_t fast_int_ne(int64_t a, int64_t b) { return a != b; }
static inline int64_t fast_int_lt(int64_t a, int64_t b) { return a < b; }
static inline int64_t fast_int_le(int64_t a, int64_t b) { return a <= b; }
static inline int64_t fast_int_gt(int64_t a, int64_t b) { return a > b; }
static inline int64_t fast_int_ge(int64_t a, int64_t b) { return a >= b; }

static inline int64_t fast_pow(int64_t base, int64_t exp) {
    /* Exponentiation by squaring, wrapping like the assembly backend.
     * Negative exponents yield 0 by contract (the interpreter promotes
     * `**` through double math and never calls this primitive). */
    if (exp < 0) return 0;
    uint64_t result = 1;
    uint64_t b = (uint64_t)base;
    uint64_t e = (uint64_t)exp;
    while (e) {
        if (e & 1) result *= b;
        b *= b;
        e >>= 1;
    }
    return (int64_t)result;
}

static inline int64_t fast_string_eq(const char* a, const char* b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

#endif /* MZ_ASM_OPS */

#ifdef __cplusplus
}
#endif

#endif /* FAST_OPS_H */
