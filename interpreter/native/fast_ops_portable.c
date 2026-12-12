/*
 * Portable C backend for the fast_ops helper surface.
 *
 * Used on architectures without a hand-written assembly backend
 * (everything except x86_64 and aarch64) and whenever the build sets
 * MOZHI_ASM=0. The functions implement exactly the same contracts as the
 * assembly backends; see include/fast_ops.h.
 */

#include "fast_ops.h"
#include <string.h>

int64_t fast_int_add(int64_t a, int64_t b) { return a + b; }
int64_t fast_int_sub(int64_t a, int64_t b) { return a - b; }
int64_t fast_int_mul(int64_t a, int64_t b) { return a * b; }

int64_t fast_int_div(int64_t a, int64_t b) {
    if (b == 0) return 0;
    return a / b;
}

int64_t fast_int_mod(int64_t a, int64_t b) {
    if (b == 0) return 0;
    return a % b;
}

int64_t fast_int_eq(int64_t a, int64_t b) { return a == b ? 1 : 0; }
int64_t fast_int_lt(int64_t a, int64_t b) { return a < b ? 1 : 0; }
int64_t fast_int_gt(int64_t a, int64_t b) { return a > b ? 1 : 0; }

int64_t fast_string_eq(const char* a, const char* b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    return strcmp(a, b) == 0 ? 1 : 0;
}

int64_t fast_pow(int64_t base, int64_t exp) {
    int64_t result = 1;
    while (exp > 0) {
        if (exp & 1) result *= base;
        exp >>= 1;
        if (exp == 0) break;
        base *= base;
    }
    return result;
}

int64_t fast_pow_ov(int64_t base, int64_t exp, int64_t* out) {
    int64_t result = 1;
    if (exp < 0) return 1;  /* contract: exp >= 0 */
    while (exp > 0) {
        if (exp & 1) {
            if (__builtin_mul_overflow(result, base, &result)) return 1;
        }
        exp >>= 1;
        if (exp == 0) break;  /* skip the final square (mirrors the asm) */
        if (__builtin_mul_overflow(base, base, &base)) {
            /* base^2 no longer fits: every remaining exponent bit only
             * grows the magnitude, and exp > 0 is guaranteed here, so the
             * final value cannot fit int64. */
            return 1;
        }
    }
    if (out) *out = result;
    return 0;
}
