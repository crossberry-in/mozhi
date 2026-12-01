/*
 * mz_math.cpp — native `math` module.
 *
 * import math
 * math.pi, math.e, math.tau
 * math.sqrt(x)  math.pow(b, e)  math.abs(x)  math.floor(x)  math.ceil(x)
 * math.round(x[, precision])  math.log(x)  math.log10(x)
 * math.sin/cos/tan/asin/acos/atan/atan2
 * math.min(values)  math.max(values)  math.sum(values)  math.average(values)
 * math.random()  math.random_int(lo, hi)  math.seed(n)  math.safe_div(a, b)
 *
 * Numeric error policy:
 *  - domain violations (sqrt(-1), log(0)) return OBJ_ERROR, never NaN
 *  - results that overflow to infinity return OBJ_ERROR ("overflow")
 *  - math.safe_div(a, b) returns null for a zero divisor instead of erroring
 *  - math.random() is a non-cryptographic PRNG (xorshift64*) seeded from
 *    time+pid on first use; math.seed(n) makes sequences reproducible.
 */
#include "mz_modules.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

/* ---------- PRNG (xorshift64*) ---------- */
static unsigned long long g_rng_state = 0;

static unsigned long long rng_next(void) {
    if (g_rng_state == 0) {
        g_rng_state = (unsigned long long)time(NULL) * 6364136223846793005ULL
                    ^ ((unsigned long long)getpid() << 32) ^ 0x9E3779B97F4A7C15ULL;
        if (g_rng_state == 0) g_rng_state = 88172645463325252ULL;
    }
    unsigned long long x = g_rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng_state = x;
    return x * 2685821657736338717ULL;
}

/* ---------- helpers ---------- */

static Object* num_result(double v) {
    if (isnan(v)) return mz_errorf("math: result is not a number");
    if (isinf(v)) return mz_errorf("math: overflow (result is infinite)");
    return object_float_new(v);
}

static double get_num(Object* args, int i, const char* fn, int* err) {
    int ok = 0;
    double v = mz_arg_number(args, i, &ok);
    *err = ok;   /* 1 on success, 0 on failure */
    if (!ok) return 0;
    (void)fn;
    return v;
}

/* Collect numbers from either an array argument or varargs. Returns malloc'd
 * array; sets *err on non-number members. */
static double* collect_numbers(Object* args, int start, int* count, int* err) {
    *err = 0;
    *count = 0;
    int total = mz_argc(args);
    if (total <= start) return NULL;

    Object* first = args->as.array.elements[start];
    double* vals = NULL;

    if (first->type == OBJ_ARRAY) {
        int n = first->as.array.count;
        vals = static_cast<double*>(malloc(sizeof(double) * (n > 0 ? n : 1)));
        for (int i = 0; i < n; i++) {
            Object* e = first->as.array.elements[i];
            if (e->type == OBJ_INT) vals[i] = (double)e->as.int_val;
            else if (e->type == OBJ_FLOAT) vals[i] = e->as.float_val;
            else {
                free(vals);
                *err = 1;
                return NULL;
            }
        }
        *count = n;
        return vals;
    }

    vals = static_cast<double*>(malloc(sizeof(double) * (total - start)));
    for (int i = start; i < total; i++) {
        Object* e = args->as.array.elements[i];
        if (e->type == OBJ_INT) vals[*count] = (double)e->as.int_val;
        else if (e->type == OBJ_FLOAT) vals[*count] = e->as.float_val;
        else { free(vals); *err = 1; return NULL; }
        (*count)++;
    }
    return vals;
}

/* Return int when both inputs were ints and the result is integral, else float */
static Object* numeric_result(double v, int prefer_int) {
    if (isnan(v)) return mz_errorf("math: result is not a number");
    if (isinf(v)) return mz_errorf("math: overflow (result is infinite)");
    if (prefer_int && v == (double)(long long)v && v >= -2147483648.0 && v <= 2147483647.0) {
        return object_int_new((int)v);
    }
    return object_float_new(v);
}

/* ---------- functions ---------- */

static Object* math_sqrt(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.sqrt(x): expected 1 argument");
    int err = 0;
    double x = get_num(args, 0, "math.sqrt", &err);
    if (!err) return mz_errorf("math.sqrt(x): x must be a number");
    if (x < 0) return mz_errorf("math.sqrt: domain error (x must be >= 0)");
    return num_result(sqrt(x));
}

static Object* math_pow(Object* args) {
    if (mz_argc(args) < 2) return mz_errorf("math.pow(base, exponent): expected 2 arguments");
    int err = 0;
    double b = get_num(args, 0, "math.pow", &err);
    double e = get_num(args, 1, "math.pow", &err);
    if (!err) return mz_errorf("math.pow: arguments must be numbers");
    return num_result(pow(b, e));
}

static Object* math_abs(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.abs(x): expected 1 argument");
    Object* v = args->as.array.elements[0];
    if (v->type == OBJ_INT) {
        if (v->as.int_val == (-0x7fffffffffffffffLL - 1)) return object_float_new(fabs((double)v->as.int_val));
        return object_int_new(v->as.int_val < 0 ? -v->as.int_val : v->as.int_val);
    }
    int err = 0;
    double x = get_num(args, 0, "math.abs", &err);
    if (!err) return mz_errorf("math.abs(x): x must be a number");
    return num_result(fabs(x));
}

static Object* math_floor(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.floor(x): expected 1 argument");
    int err = 0;
    double x = get_num(args, 0, "math.floor", &err);
    if (!err) return mz_errorf("math.floor(x): x must be a number");
    if (x < -2147483648.0 || x > 2147483647.0) return mz_errorf("math.floor: overflow");
    return object_int_new((int)floor(x));
}

static Object* math_ceil(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.ceil(x): expected 1 argument");
    int err = 0;
    double x = get_num(args, 0, "math.ceil", &err);
    if (!err) return mz_errorf("math.ceil(x): x must be a number");
    if (x < -2147483648.0 || x > 2147483647.0) return mz_errorf("math.ceil: overflow");
    return object_int_new((int)ceil(x));
}

static Object* math_round(Object* args) {
    int total = mz_argc(args);
    if (total < 1) return mz_errorf("math.round(x[, precision]): expected at least 1 argument");
    Object* v = args->as.array.elements[0];
    if (v->type == OBJ_INT && total < 2) return object_int_new(v->as.int_val);
    int err = 0;
    double x = get_num(args, 0, "math.round", &err);
    if (!err) return mz_errorf("math.round: x must be a number");
    if (total < 2) return object_int_new((int)llround(x));

    long long p = mz_arg_int(args, 1, &err);
    if (p < 0 || p > 15) return mz_errorf("math.round: precision must be 0..15");
    if (!err) return mz_errorf("math.round: precision must be an integer");
    double mult = pow(10.0, (double)p);
    double r = round(x * mult) / mult;
    if (p == 0) return object_int_new((int)llround(x));
    return num_result(r);
}

static Object* math_sin(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.sin(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.sin", &err);
    if (!err) return mz_errorf("math.sin(x): x must be a number");
    return num_result(sin(x));
}
static Object* math_cos(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.cos(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.cos", &err);
    if (!err) return mz_errorf("math.cos(x): x must be a number");
    return num_result(cos(x));
}
static Object* math_tan(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.tan(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.tan", &err);
    if (!err) return mz_errorf("math.tan(x): x must be a number");
    return num_result(tan(x));
}
static Object* math_asin(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.asin(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.asin", &err);
    if (!err) return mz_errorf("math.asin(x): x must be a number");
    if (x < -1 || x > 1) return mz_errorf("math.asin: domain error (x must be in [-1, 1])");
    return num_result(asin(x));
}
static Object* math_acos(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.acos(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.acos", &err);
    if (!err) return mz_errorf("math.acos(x): x must be a number");
    if (x < -1 || x > 1) return mz_errorf("math.acos: domain error (x must be in [-1, 1])");
    return num_result(acos(x));
}
static Object* math_atan(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.atan(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.atan", &err);
    if (!err) return mz_errorf("math.atan(x): x must be a number");
    return num_result(atan(x));
}
static Object* math_atan2(Object* args) {
    if (mz_argc(args) < 2) return mz_errorf("math.atan2(y, x): expected 2 arguments");
    int err = 0; double y = get_num(args, 0, "math.atan2", &err);
    double x = get_num(args, 1, "math.atan2", &err);
    if (!err) return mz_errorf("math.atan2: arguments must be numbers");
    return num_result(atan2(y, x));
}
static Object* math_exp(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.exp(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.exp", &err);
    if (!err) return mz_errorf("math.exp(x): x must be a number");
    return num_result(exp(x));
}

static Object* math_log(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.log(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.log", &err);
    if (!err) return mz_errorf("math.log(x): x must be a number");
    if (x <= 0) return mz_errorf("math.log: domain error (x must be > 0)");
    return num_result(log(x));
}

static Object* math_log10(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.log10(x): expected 1 argument");
    int err = 0; double x = get_num(args, 0, "math.log10", &err);
    if (!err) return mz_errorf("math.log10(x): x must be a number");
    if (x <= 0) return mz_errorf("math.log10: domain error (x must be > 0)");
    return num_result(log10(x));
}

static Object* math_min(Object* args) {
    int err = 0, count = 0;
    double* vals = collect_numbers(args, 0, &count, &err);
    if (err) return mz_errorf("math.min: values must be numbers");
    if (!vals || count == 0) { free(vals); return mz_errorf("math.min: at least one value required"); }
    double m = vals[0];
    for (int i = 1; i < count; i++) if (vals[i] < m) m = vals[i];
    free(vals);
    return numeric_result(m, 1);
}

static Object* math_max(Object* args) {
    int err = 0, count = 0;
    double* vals = collect_numbers(args, 0, &count, &err);
    if (err) return mz_errorf("math.max: values must be numbers");
    if (!vals || count == 0) { free(vals); return mz_errorf("math.max: at least one value required"); }
    double m = vals[0];
    for (int i = 1; i < count; i++) if (vals[i] > m) m = vals[i];
    free(vals);
    return numeric_result(m, 1);
}

static Object* math_sum(Object* args) {
    int err = 0, count = 0;
    double* vals = collect_numbers(args, 0, &count, &err);
    if (err) return mz_errorf("math.sum: values must be numbers");
    if (!vals || count == 0) { free(vals); return mz_errorf("math.sum: at least one value required"); }
    double s = 0;
    for (int i = 0; i < count; i++) s += vals[i];
    free(vals);
    return numeric_result(s, 1);
}

static Object* math_average(Object* args) {
    int err = 0, count = 0;
    double* vals = collect_numbers(args, 0, &count, &err);
    if (err) return mz_errorf("math.average: values must be numbers");
    if (!vals || count == 0) { free(vals); return mz_errorf("math.average: empty value list"); }
    double s = 0;
    for (int i = 0; i < count; i++) s += vals[i];
    free(vals);
    return num_result(s / count);
}

static Object* math_random(Object* args) {
    (void)args;
    return object_float_new((double)(rng_next() >> 11) / 9007199254740992.0);
}

static Object* math_random_int(Object* args) {
    if (mz_argc(args) < 2) return mz_errorf("math.random_int(lo, hi): expected 2 arguments");
    int err = 0;
    long long lo = mz_arg_int(args, 0, &err);
    long long hi = mz_arg_int(args, 1, &err);
    if (!err) return mz_errorf("math.random_int: bounds must be integers");
    if (lo > hi) return mz_errorf("math.random_int: lo must be <= hi");
    unsigned long long range = (unsigned long long)(hi - lo + 1);
    unsigned long long r = rng_next();
    unsigned long long limit = UINT64_MAX - (UINT64_MAX % range);
    while (r >= limit) r = rng_next();   /* rejection sampling: no modulo bias */
    return object_int_new((int)(lo + (long long)(r % range)));
}

static Object* math_seed(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("math.seed(n): expected 1 argument");
    int err = 0;
    long long n = mz_arg_int(args, 0, &err);
    if (!err) return mz_errorf("math.seed: seed must be an integer");
    g_rng_state = (unsigned long long)n;
    if (g_rng_state == 0) g_rng_state = 88172645463325252ULL;
    return object_null_new();
}

static Object* math_safe_div(Object* args) {
    if (mz_argc(args) < 2) return mz_errorf("math.safe_div(a, b): expected 2 arguments");
    int err = 0;
    double a = get_num(args, 0, "math.safe_div", &err);
    double b = get_num(args, 1, "math.safe_div", &err);
    if (!err) return mz_errorf("math.safe_div: arguments must be numbers");
    if (b == 0) return object_null_new();   /* documented: null on zero divisor */
    double r = a / b;
    if (isinf(r) || isnan(r)) return mz_errorf("math.safe_div: overflow");
    return object_float_new(r);
}

/* ---------- module assembly ---------- */

Object* mz_math_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "pi", object_float_new(3.14159265358979323846));
    env_set(menv, "e",  object_float_new(2.71828182845904523536));
    env_set(menv, "tau", object_float_new(6.28318530717958647692));

    static const struct { const char* name; Object* (*fn)(Object*); } fns[] = {
        { "sqrt", math_sqrt }, { "pow", math_pow }, { "abs", math_abs },
        { "floor", math_floor }, { "ceil", math_ceil }, { "round", math_round },
        { "sin", math_sin }, { "cos", math_cos }, { "tan", math_tan },
        { "asin", math_asin }, { "acos", math_acos }, { "atan", math_atan },
        { "atan2", math_atan2 }, { "exp", math_exp },
        { "log", math_log }, { "log10", math_log10 },
        { "min", math_min }, { "max", math_max },
        { "sum", math_sum }, { "average", math_average },
        { "random", math_random }, { "random_int", math_random_int },
        { "seed", math_seed }, { "safe_div", math_safe_div },
    };
    for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
        env_set(menv, fns[i].name, object_builtin_new_fn(fns[i].name, fns[i].fn));
    }
    return object_module_new("math", menv);
}
