/*
 * hello_module.c — reference MZX library module (prototype + test fixture).
 *
 * Implements the MZX Library Module ABI v1 (mzx_abi.h) with exports
 * exercising every value type: int, float, string, bool, null, array,
 * map, and errors. Built as a shared library and packaged with
 * `mz pkg build --format mzx`.
 */
#include "mzx_abi.h"

#include <stdlib.h>
#include <string.h>

/* lifecycle counters (process-wide, init-once enforcement proof) */
static long g_init_count = 0;
static long g_shutdown_count = 0;

/* error value that takes ownership of an already-allocated message */
static mz_value* vnew_error_take(char* msg) {
    if (!msg) return NULL;
    mz_value* out = (mz_value*)calloc(1, sizeof(mz_value));
    if (!out) { free(msg); return NULL; }
    out->type = MZ_VALUE_ERROR;
    out->as.e.message = msg;
    return out;
}

/* ---------- exports ---------- */

static mz_value* ex_hello(const mz_value* args, size_t argc) {
    (void)args; (void)argc;
    return mz_value_string_new("hello from a compiled MZX module");
}

/* add(a, b) -> int  (accepts int or bool arguments like the runtime ABI) */
static mz_value* ex_add(const mz_value* args, size_t argc) {
    if (argc < 2 || !args || args->type != MZ_VALUE_ARRAY) {
        return mz_value_error_new("add: expected 2 arguments");
    }
    const mz_value* a = args->as.a.items[0];
    const mz_value* b = args->as.a.items[1];
    if (!a || !b || a->type != MZ_VALUE_INT || b->type != MZ_VALUE_INT) {
        return mz_value_error_new("add: arguments must be integers");
    }
    return mz_value_int_new(a->as.i + b->as.i);
}

/* pi() -> float */
static mz_value* ex_pi(const mz_value* args, size_t argc) {
    (void)args; (void)argc;
    return mz_value_float_new(3.14159265358979323846);
}

/* toggle(v) -> bool */
static mz_value* ex_toggle(const mz_value* args, size_t argc) {
    if (argc < 1 || !args || args->type != MZ_VALUE_ARRAY) {
        return mz_value_error_new("toggle: expected 1 argument");
    }
    const mz_value* v = args->as.a.items[0];
    if (!v || v->type != MZ_VALUE_BOOL) {
        return mz_value_error_new("toggle: argument must be a boolean");
    }
    return mz_value_bool_new(!v->as.b);
}

/* clear() -> null */
static mz_value* ex_clear(const mz_value* args, size_t argc) {
    (void)args; (void)argc;
    return mz_value_null_new();
}

/* sum_all(values) -> int: array argument traversal */
static mz_value* ex_sum_all(const mz_value* args, size_t argc) {
    if (argc < 1 || !args || args->type != MZ_VALUE_ARRAY) {
        return mz_value_error_new("sum_all: expected 1 argument");
    }
    const mz_value* arr = args->as.a.items[0];
    if (!arr || arr->type != MZ_VALUE_ARRAY) {
        return mz_value_error_new("sum_all: argument must be an array");
    }
    long long total = 0;
    for (size_t i = 0; i < arr->as.a.count; i++) {
        const mz_value* e = arr->as.a.items[i];
        if (!e || e->type != MZ_VALUE_INT) {
            return mz_value_error_new("sum_all: array elements must be integers");
        }
        total += e->as.i;
    }
    return mz_value_int_new(total);
}

/* stats(values) -> map: builds a map return value */
static mz_value* ex_stats(const mz_value* args, size_t argc) {
    if (argc < 1 || !args || args->type != MZ_VALUE_ARRAY) {
        return mz_value_error_new("stats: expected 1 argument");
    }
    const mz_value* arr = args->as.a.items[0];
    if (!arr || arr->type != MZ_VALUE_ARRAY || arr->as.a.count == 0) {
        return mz_value_error_new("stats: argument must be a non-empty array");
    }
    long long total = 0, mn = 0, mx = 0;
    for (size_t i = 0; i < arr->as.a.count; i++) {
        const mz_value* e = arr->as.a.items[i];
        if (!e || e->type != MZ_VALUE_INT) {
            return mz_value_error_new("stats: array elements must be integers");
        }
        total += e->as.i;
        if (i == 0 || e->as.i < mn) mn = e->as.i;
        if (i == 0 || e->as.i > mx) mx = e->as.i;
    }
    mz_value* out = mz_value_map_new(5);
    if (!out) return NULL;
    mz_value_map_set(out, "count", mz_value_int_new((long long)arr->as.a.count));
    mz_value_map_set(out, "sum", mz_value_int_new(total));
    mz_value_map_set(out, "min", mz_value_int_new(mn));
    mz_value_map_set(out, "max", mz_value_int_new(mx));
    mz_value_map_set(out, "avg", mz_value_float_new((double)total / (double)arr->as.a.count));
    return out;
}

/* map_sum(point) -> int: reads a map argument {x, y} */
static mz_value* ex_map_sum(const mz_value* args, size_t argc) {
    if (argc < 1 || !args || args->type != MZ_VALUE_ARRAY) {
        return mz_value_error_new("map_sum: expected 1 argument");
    }
    const mz_value* m = args->as.a.items[0];
    if (!m || m->type != MZ_VALUE_MAP) {
        return mz_value_error_new("map_sum: argument must be a map");
    }
    long long x = 0, y = 0;
    int have_x = 0, have_y = 0;
    for (size_t i = 0; i < m->as.m.count; i++) {
        const char* k = m->as.m.keys[i];
        const mz_value* v = m->as.m.values[i];
        if (!v || v->type != MZ_VALUE_INT) continue;
        if (k && strcmp(k, "x") == 0) { x = v->as.i; have_x = 1; }
        if (k && strcmp(k, "y") == 0) { y = v->as.i; have_y = 1; }
    }
    if (!have_x || !have_y) {
        return mz_value_error_new("map_sum: map needs integer keys 'x' and 'y'");
    }
    return mz_value_int_new(x + y);
}

/* fail_with(msg) -> error: error propagation across the ABI */
static mz_value* ex_fail_with(const mz_value* args, size_t argc) {
    if (argc < 1 || !args || args->type != MZ_VALUE_ARRAY) {
        return mz_value_error_new("fail_with: expected 1 argument");
    }
    const mz_value* v = args->as.a.items[0];
    if (!v || v->type != MZ_VALUE_STRING) {
        return mz_value_error_new("fail_with: argument must be a string");
    }
    /* message like "custom: <text>" so tests can verify propagation */
    size_t n = strlen(v->as.s.ptr);
    char* msg = (char*)malloc(n + 10);
    if (!msg) return NULL;
    memcpy(msg, "custom: ", 8);
    memcpy(msg + 8, v->as.s.ptr, n + 1);
    mz_value* e = vnew_error_take(msg);
    return e;
}

/* round_trip(values...) -> array: variadic + deep copy-back (arrays and
 * maps recurse; exercises nested value conversion in both directions) */
static mz_value* copy_value(const mz_value* v) {
    if (!v) return NULL;
    switch (v->type) {
        case MZ_VALUE_NULL:   return mz_value_null_new();
        case MZ_VALUE_INT:    return mz_value_int_new(v->as.i);
        case MZ_VALUE_FLOAT:  return mz_value_float_new(v->as.f);
        case MZ_VALUE_BOOL:   return mz_value_bool_new(v->as.b);
        case MZ_VALUE_STRING: return mz_value_string_new(v->as.s.ptr);
        case MZ_VALUE_ARRAY: {
            mz_value* arr = mz_value_array_new(v->as.a.count);
            if (!arr) return NULL;
            for (size_t i = 0; i < v->as.a.count; i++) {
                mz_value* e = copy_value(v->as.a.items[i]);
                if (!e) { mz_value_free(arr); return NULL; }
                mz_value_array_push(arr, e);
            }
            return arr;
        }
        case MZ_VALUE_MAP: {
            mz_value* map = mz_value_map_new(v->as.m.count);
            if (!map) return NULL;
            for (size_t i = 0; i < v->as.m.count; i++) {
                mz_value* e = copy_value(v->as.m.values[i]);
                if (!e) { mz_value_free(map); return NULL; }
                mz_value_map_set(map, v->as.m.keys[i], e);
            }
            return map;
        }
        default: return NULL;
    }
}

static mz_value* ex_round_trip(const mz_value* args, size_t argc) {
    mz_value* out = mz_value_array_new(argc);
    if (!out) return NULL;
    for (size_t i = 0; i < argc; i++) {
        const mz_value* v = args && args->type == MZ_VALUE_ARRAY ? args->as.a.items[i] : NULL;
        mz_value* copy = v ? copy_value(v) : NULL;
        if (!copy) { mz_value_free(out); return mz_value_error_new("round_trip: unsupported element"); }
        mz_value_array_push(out, copy);
    }
    return out;
}

/* init_count() -> int: proves init-once per process */
static mz_value* ex_init_count(const mz_value* args, size_t argc) {
    (void)args; (void)argc;
    return mz_value_int_new(g_init_count);
}

/* shutdown_count() -> int: shutdown hook observability */
static mz_value* ex_shutdown_count(const mz_value* args, size_t argc) {
    (void)args; (void)argc;
    return mz_value_int_new(g_shutdown_count);
}

/* ---------- module descriptor ---------- */

static const mz_export k_exports[] = {
    { "hello",          0, ex_hello },
    { "add",            2, ex_add },
    { "pi",             0, ex_pi },
    { "toggle",         1, ex_toggle },
    { "clear",          0, ex_clear },
    { "sum_all",        1, ex_sum_all },
    { "stats",          1, ex_stats },
    { "map_sum",        1, ex_map_sum },
    { "fail_with",      1, ex_fail_with },
    { "round_trip",    -1, ex_round_trip },
    { "init_count",     0, ex_init_count },
    { "shutdown_count", 0, ex_shutdown_count },
};

const mz_module_desc* mz_module_init(void) {
    g_init_count++;
    static const mz_module_desc desc = {
        "hello-mod",         /* module identity == container metadata name */
        "1.0.0",
        MZX_ABI_VERSION,
        sizeof(k_exports) / sizeof(k_exports[0]),
        k_exports,
    };
    return &desc;
}

void mz_module_shutdown(void) {
    g_shutdown_count++;
}
