/* Standalone correctness harness for the arch backends (v3.13 speed work).
 * Cross-compiled against fast_ops_aarch64.S and executed under
 * qemu-aarch64-static to verify the arm64 assembly semantics; the native
 * x86_64 build runs the same file against fast_ops.S. */
#include "fast_ops.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static int failures = 0;

static void expect_int(const char* what, int64_t got, int64_t want) {
    if (got != want) {
        printf("FAIL %s: got %lld want %lld\n", what, (long long)got,
               (long long)want);
        failures++;
    }
}

static void expect_ovf(const char* what, int64_t base, int64_t exp,
                       int want_ovf, int64_t want_val) {
    int64_t out = 0;
    int64_t ovf = fast_pow_ov(base, exp, &out);
    if (ovf != want_ovf || (!ovf && out != want_val)) {
        printf("FAIL %s: ovf=%lld out=%lld (want ovf=%d val=%lld)\n", what,
               (long long)ovf, (long long)out, want_ovf,
               (long long)want_val);
        failures++;
    }
}

int main(void) {
    /* arithmetic helpers */
    expect_int("add", fast_int_add(2, 3), 5);
    expect_int("sub", fast_int_sub(10, 4), 6);
    expect_int("mul", fast_int_mul(-6, 7), -42);
    expect_int("div", fast_int_div(7, 2), 3);
    expect_int("div0", fast_int_div(1, 0), 0);
    expect_int("mod", fast_int_mod(7, 2), 1);
    expect_int("mod0", fast_int_mod(1, 0), 0);
    expect_int("eq", fast_int_eq(5, 5), 1);
    expect_int("eq2", fast_int_eq(5, 4), 0);
    expect_int("lt", fast_int_lt(-2, 3), 1);
    expect_int("gt", fast_int_gt(-2, 3), 0);
    expect_int("stre q", fast_string_eq("abc", "abc"), 1);
    expect_int("strne", fast_string_eq("abc", "abd"), 0);

    /* fast_pow_ov: exact int64 results */
    expect_ovf("0^0", 0, 0, 0, 1);
    expect_ovf("5^0", 5, 0, 0, 1);
    expect_ovf("0^5", 0, 5, 0, 0);
    expect_ovf("2^10", 2, 10, 0, 1024);
    expect_ovf("2^62", 2, 62, 0, 4611686018427387904LL);
    expect_ovf("(-2)^3", -2, 3, 0, -8);
    expect_ovf("(-2)^4", -2, 4, 0, 16);
    expect_ovf("1^100000", 1, 100000, 0, 1);
    expect_ovf("(-1)^100001", -1, 100001, 0, -1);
    expect_ovf("3^1", 3, 1, 0, 3);
    expect_ovf("2^1", 2, 1, 0, 2);
    expect_ovf("(-3)^1", -3, 1, 0, -3);
    expect_ovf("INT64_MIN^1", (-0x7fffffffffffffffLL - 1), 1, 0,
               (-0x7fffffffffffffffLL - 1));

    /* overflow cases: true value does not fit int64 */
    expect_ovf("2^63", 2, 63, 1, 0);
    expect_ovf("(-2)^63", -2, 63, 0, (-0x7fffffffffffffffLL - 1)); /* -2^63 == INT64_MIN, representable */
    expect_ovf("(-2)^64", -2, 64, 1, 0);
    expect_ovf("(-2)^65", -2, 65, 1, 0);
    expect_ovf("10^19", 10, 19, 1, 0);
    expect_ovf("3037000500^2", 3037000500LL, 2, 1, 0);
    expect_ovf("INT64_MIN^2", (-0x7fffffffffffffffLL - 1), 2, 1, 0);
    expect_ovf("INT64_MIN^3", (-0x7fffffffffffffffLL - 1), 3, 1, 0);

    /* exhaustive small-grid cross-check vs naive reference (exponents up
     * to 63 so the boundary cases around 2^63 are covered) */
    for (int64_t b = -30; b <= 30; b++) {
        for (int64_t e = 0; e <= 63; e++) {
            /* naive reference with overflow detection */
            int64_t ref = 1, base = b;
            int64_t exp = e;
            int ovf = 0;
            while (exp > 0) {
                if (exp & 1) {
                    int64_t t;
                    if (__builtin_mul_overflow(ref, base, &t)) { ovf = 1; break; }
                    ref = t;
                }
                exp >>= 1;
                if (exp == 0) break;
                if (__builtin_mul_overflow(base, base, &base)) { ovf = 1; break; }
            }
            int64_t out = 0;
            int64_t got = fast_pow_ov(b, e, &out);
            if (got != ovf || (!ovf && out != ref)) {
                printf("FAIL grid %lld^%lld: got ovf=%lld out=%lld, want ovf=%d ref=%lld\n",
                       (long long)b, (long long)e, (long long)got,
                       (long long)out, ovf, (long long)ref);
                failures++;
            }
        }
    }

    if (failures == 0) {
        printf("fast_ops harness: all checks passed\n");
        return 0;
    }
    printf("fast_ops harness: %d failures\n", failures);
    return 1;
}
