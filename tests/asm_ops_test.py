#!/usr/bin/env python3
"""Parity test: native/fast_ops.S assembly primitives vs the C fallbacks.

Compiles a generated harness against include/fast_ops.h and (when the
assembly backend is available for this platform) the built fast_ops.o
object. Every arithmetic/comparison primitive is checked across an
edge-value grid, so a divergent backend fails loudly instead of silently
changing interpreter semantics.

On platforms without an assembly backend (macOS, Windows, other arches)
the harness still runs and validates the C fallbacks themselves.
"""
import os
import platform
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INC = ROOT / "interpreter" / "include"
OBJ = ROOT / "interpreter" / "build" / "native" / "fast_ops.o"

HARNESS = r"""
#include "fast_ops.h"
#include <stdio.h>
#include <string.h>

static int fails = 0;

static int64_t ref_add(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
static int64_t ref_sub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
static int64_t ref_mul(int64_t a, int64_t b) { return (int64_t)((uint64_t)a * (uint64_t)b); }

static void check_i(const char* name, int64_t got, int64_t want,
                    int64_t a, int64_t b) {
    if (got != want) {
        printf("FAIL %s(%lld, %lld): got %lld want %lld\n", name,
               (long long)a, (long long)b, (long long)got, (long long)want);
        fails++;
    }
}

int main(void) {
    static const int64_t vals[] = {
        0, 1, -1, 2, 3, -2, 7, -7, 63, 64, 65, -63, -64,
        255, -255, 1000000, -1000000,
        9223372036854775807LL, -9223372036854775807LL - 1
    };
    const int n = (int)(sizeof(vals) / sizeof(vals[0]));
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            int64_t a = vals[i], b = vals[j];
            check_i("add", fast_int_add(a, b), ref_add(a, b), a, b);
            check_i("sub", fast_int_sub(a, b), ref_sub(a, b), a, b);
            check_i("mul", fast_int_mul(a, b), ref_mul(a, b), a, b);
            check_i("eq",  fast_int_eq(a, b),  a == b, a, b);
            check_i("ne",  fast_int_ne(a, b),  a != b, a, b);
            check_i("lt",  fast_int_lt(a, b),  a < b,  a, b);
            check_i("le",  fast_int_le(a, b),  a <= b, a, b);
            check_i("gt",  fast_int_gt(a, b),  a > b,  a, b);
            check_i("ge",  fast_int_ge(a, b),  a >= b, a, b);
            if (b != 0 && !(a == INT64_MIN && b == -1)) {
                check_i("div", fast_int_div(a, b), a / b, a, b);
                check_i("mod", fast_int_mod(a, b), a % b, a, b);
            } else {
                check_i("div0", fast_int_div(a, b), 0, a, b);
                check_i("mod0", fast_int_mod(a, b), 0, a, b);
            }
        }
    }
    /* pow: wrapping exponentiation by squaring vs a naive uint64 loop. */
    for (int i = 0; i < n; i++) {
        for (int e = 0; e <= 64; e += 7) {
            int64_t base = vals[i];
            uint64_t r = 1, b = (uint64_t)base;
            for (int k = 0; k < e; k++) r *= b;
            check_i("pow", fast_pow(base, e), (int64_t)r, base, e);
        }
        check_i("pow_neg", fast_pow(vals[i], -1), 0, vals[i], -1);
    }
    /* string equality */
    struct { const char* a; const char* b; int want; } sc[] = {
        {"", "", 1}, {"a", "a", 1}, {"a", "b", 0}, {"ab", "a", 0},
        {"a", "ab", 0}, {"hello world", "hello world", 1},
        {"hello world!", "hello world", 0}, {"\x80", "\x80", 1},
    };
    for (unsigned k = 0; k < sizeof(sc) / sizeof(sc[0]); k++) {
        check_i("streq", fast_string_eq(sc[k].a, sc[k].b), sc[k].want, 0, 0);
    }
    check_i("streq_null", fast_string_eq(NULL, ""), 0, 0, 0);
    check_i("streq_same_ptr", fast_string_eq("x", "x"), 1, 0, 0);

    if (fails == 0) {
        printf("ASM_OPS_PARITY_OK MZ_ASM_OPS=%d\n", MZ_ASM_OPS);
        return 0;
    }
    printf("%d mismatches (MZ_ASM_OPS=%d)\n", fails, MZ_ASM_OPS);
    return 1;
}
"""


def main() -> int:
    system = platform.system()
    machine = platform.machine().lower()
    asm_supported = (
        system == "Linux"
        and machine in ("x86_64", "amd64", "aarch64", "arm64")
        and os.environ.get("MZ_NO_ASM_OPS") != "1"
    )
    if asm_supported and not OBJ.is_file():
        # The Makefile builds fast_ops.o together with the binary; if the
        # test runs against a tree where only the object is missing, build it.
        subprocess.run(
            ["make", "-C", str(ROOT / "interpreter"),
             str(OBJ.relative_to(ROOT / "interpreter"))],
            check=True, capture_output=True,
        )

    with tempfile.TemporaryDirectory(prefix="mz-asm-ops-") as tmp:
        harness = Path(tmp) / "harness.c"
        harness.write_text(HARNESS)
        binary = Path(tmp) / "harness"
        cmd = ["cc", "-std=c11", "-O2", "-Wall", "-Wextra",
               f"-I{INC}", str(harness), "-o", str(binary)]
        if asm_supported and OBJ.is_file():
            cmd.append(str(OBJ))
        cc = subprocess.run(cmd, capture_output=True, text=True)
        if cc.returncode != 0:
            print("harness compile failed:\n" + cc.stderr)
            return 1
        run = subprocess.run([str(binary)], capture_output=True, text=True)
        print(run.stdout, end="")
        return run.returncode


if __name__ == "__main__":
    sys.exit(main())
