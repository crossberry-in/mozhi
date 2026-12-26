#define _POSIX_C_SOURCE 200809L
#include "object.h"
#include "environment.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h>
#ifdef _WIN32
    #include <direct.h>
    #include <process.h>
    #define popen _popen
    #define pclose _pclose
    #define getpid _getpid
#else
    #include <sys/types.h>
    #include <dirent.h>
    #include <unistd.h>
#endif

/* ---- Object shell pool (v3.5 performance) ----
 * Tree-walking evaluation allocates a fresh Object shell for nearly every
 * intermediate value (each read of a variable, each arithmetic result,
 * each comparison). Profiling the 1M-iteration loop showed ~22M
 * malloc/free operations per 1M iterations. A per-thread free list turns
 * the shell alloc/free into a couple of pointer ops; payload memory is
 * still malloc'd/freed normally. thread_local keeps the interpreter
 * safe for the multi-threaded web server (each worker gets its own pool)
 * with zero locking. */
static thread_local Object* g_obj_pool = NULL;
static thread_local int g_obj_pool_len = 0;
#define OBJ_POOL_MAX 8192   /* retained shells (~400KB/thread max) */

/* ---- Immortal singletons for null / true / false ----
 * These are produced constantly (missing map keys, comparison results,
 * statement values) and are immutable, so they are shared process-wide.
 * object_free ignores them, so no reference counting is needed. */
static Object g_null_singleton  = { OBJ_NULL,     { 0 }, 1 };
static Object make_boolean_singleton(int value) {
    Object obj = {};
    obj.type = OBJ_BOOLEAN;
    obj.as.bool_val = value;
    obj.ref_count = 1;
    return obj;
}
static Object g_true_singleton = make_boolean_singleton(1);
static Object g_false_singleton = make_boolean_singleton(0);

/* Allocate a shell without touching its payload. Only constructors that
 * initialize every active payload member may use this helper. The public
 * object_new contract still zero-initializes the entire union. */
static Object* object_alloc_shell(ObjectType type) {
    Object* obj;
    if (g_obj_pool) {
        obj = g_obj_pool;
        memcpy(&g_obj_pool, &obj->as, sizeof(g_obj_pool)); /* freelist next pointer */
        g_obj_pool_len--;
    } else {
        obj = static_cast<Object*>(malloc(sizeof(Object)));
    }
    obj->type = type;
    obj->ref_count = 1;
    return obj;
}

Object* object_new(ObjectType type) {
    Object* obj = object_alloc_shell(type);
    memset(&obj->as, 0, sizeof(obj->as));
    return obj;
}

Object* object_int_new(long long value) {
    Object* obj = object_alloc_shell(OBJ_INT);
    obj->as.int_val = value;
    return obj;
}

Object* object_float_new(double value) {
    Object* obj = object_alloc_shell(OBJ_FLOAT);
    obj->as.float_val = value;
    return obj;
}

Object* object_string_new(const char* value) {
    Object* obj = object_new(OBJ_STRING);
    obj->as.string_val = strdup(value);
    return obj;
}

Object* object_boolean_new(int value) {
    Object* obj = value ? &g_true_singleton : &g_false_singleton;
    return obj;
}

Object* object_null_new(void) {
    return &g_null_singleton;
}

Object* object_array_new(int count) {
    Object* obj = object_new(OBJ_ARRAY);
    obj->as.array.count = count;
    obj->as.array.elements = static_cast<Object**>(calloc(count, sizeof(Object*)));
    return obj;
}

Object* object_function_new(FunctionLiteral* def, struct Environment* env) {
    Object* obj = object_new(OBJ_FUNCTION);
    obj->as.function.def = def;
    obj->as.function.env = env;
    /* The function object owns a reference to its captured environment so
     * closures that outlive their defining call (returned functions,
     * callbacks stored in maps/arrays) keep a valid scope chain. */
    env_retain(env);
    return obj;
}

Object* object_builtin_new(const char* name) {
    Object* obj = object_new(OBJ_BUILTIN);
    obj->as.builtin.name = strdup(name);
    obj->as.builtin.fn = NULL;
    return obj;
}

Object* object_builtin_new_fn(const char* name, BuiltinFn fn) {
    Object* obj = object_new(OBJ_BUILTIN);
    obj->as.builtin.name = strdup(name);
    obj->as.builtin.fn = fn;
    return obj;
}

Object* object_map_new(void) {
    Object* obj = object_new(OBJ_MAP);
    obj->as.map.keys = NULL;
    obj->as.map.values = NULL;
    obj->as.map.count = 0;
    obj->as.map.capacity = 0;
    return obj;
}

Object* object_native_new(const NativeDef* def, void* payload) {
    Object* obj = object_new(OBJ_NATIVE);
    obj->as.native.def = def;
    obj->as.native.payload = payload;
    return obj;
}

int map_set(Object* map, const char* key, Object* value) {
    if (!map || map->type != OBJ_MAP || !key) {
        object_free(value);
        return 0;
    }
    for (int i = 0; i < map->as.map.count; i++) {
        if (strcmp(map->as.map.keys[i], key) == 0) {
            object_free(map->as.map.values[i]);
            map->as.map.values[i] = value;
            return 1;
        }
    }
    if (map->as.map.count >= map->as.map.capacity) {
        int newcap = map->as.map.capacity < 8 ? 8 : map->as.map.capacity * 2;
        map->as.map.keys = static_cast<char**>(realloc(map->as.map.keys, sizeof(char*) * newcap));
        map->as.map.values = static_cast<Object**>(realloc(map->as.map.values, sizeof(Object*) * newcap));
        map->as.map.capacity = newcap;
    }
    map->as.map.keys[map->as.map.count] = strdup(key);
    map->as.map.values[map->as.map.count] = value;
    map->as.map.count++;
    return 1;
}

Object* map_get(Object* map, const char* key) {
    if (!map || map->type != OBJ_MAP || !key) return NULL;
    for (int i = 0; i < map->as.map.count; i++) {
        if (strcmp(map->as.map.keys[i], key) == 0) {
            return map->as.map.values[i];
        }
    }
    return NULL;
}

int map_has(Object* map, const char* key) {
    return map_get(map, key) != NULL;
}

int map_delete(Object* map, const char* key) {
    if (!map || map->type != OBJ_MAP || !key) return 0;
    for (int i = 0; i < map->as.map.count; i++) {
        if (strcmp(map->as.map.keys[i], key) == 0) {
            free(map->as.map.keys[i]);
            object_free(map->as.map.values[i]);
            for (int j = i; j < map->as.map.count - 1; j++) {
                map->as.map.keys[j] = map->as.map.keys[j + 1];
                map->as.map.values[j] = map->as.map.values[j + 1];
            }
            map->as.map.count--;
            return 1;
        }
    }
    return 0;
}

Object* object_return_new(Object* value) {
    Object* obj = object_new(OBJ_RETURN);
    obj->as.return_val.value = value;
    return obj;
}

Object* object_error_new(const char* message) {
    Object* obj = object_new(OBJ_ERROR);
    obj->as.error.message = strdup(message);
    return obj;
}

Object* object_module_new(const char* name, struct Environment* env) {
    Object* obj = object_new(OBJ_MODULE);
    obj->as.module.name = strdup(name);
    obj->as.module.env = env;
    obj->as.module.pub_names = NULL;
    obj->as.module.pub_count = 0;
    obj->as.module.strict_pub = 0;
    return obj;
}

Object* object_module_new_ex(const char* name, struct Environment* env,
                             char** pub_names, int pub_count, int strict_pub) {
    Object* obj = object_module_new(name, env);
    obj->as.module.pub_names = pub_names;
    obj->as.module.pub_count = pub_count;
    obj->as.module.strict_pub = strict_pub;
    return obj;
}

int object_module_is_public(Object* obj, const char* name) {
    if (!obj || obj->type != OBJ_MODULE || !obj->as.module.strict_pub) return 1;
    if (!obj->as.module.pub_names) return 0;
    for (int i = 0; i < obj->as.module.pub_count; i++) {
        if (strcmp(obj->as.module.pub_names[i], name) == 0) return 1;
    }
    return 0;
}

Object* object_clone(Object* obj) {
    if (!obj) return NULL;
    switch (obj->type) {
        case OBJ_INT:
        case OBJ_FLOAT:
            /* Immutable scalars share the object (ref-counted); callers
             * own one reference and release it with object_free. */
            obj->ref_count++;
            return obj;
        case OBJ_STRING: return object_string_new(obj->as.string_val);
        case OBJ_BOOLEAN: return object_boolean_new(obj->as.bool_val);
        case OBJ_NULL: return object_null_new();
        case OBJ_ARRAY: {
            Object* arr = object_array_new(obj->as.array.count);
            for (int i = 0; i < obj->as.array.count; i++) {
                arr->as.array.elements[i] = object_clone(obj->as.array.elements[i]);
            }
            return arr;
        }
        case OBJ_FUNCTION: {
            /* Shallow copy: def is shared; the captured environment is
             * retained per copy and released by object_free. */
            Object* fn = object_new(OBJ_FUNCTION);
            fn->as.function.def = obj->as.function.def;
            fn->as.function.env = obj->as.function.env;
            env_retain(obj->as.function.env);
            return fn;
        }
        case OBJ_BUILTIN: {
            Object* b = object_new(OBJ_BUILTIN);
            b->as.builtin.name = strdup(obj->as.builtin.name);
            /* preserve direct dispatch: a name-only clone silently lost
             * the fn pointer and broke selective imports of module
             * members that are not global builtins */
            b->as.builtin.fn = obj->as.builtin.fn;
            return b;
        }
        case OBJ_RETURN: {
            Object* r = object_new(OBJ_RETURN);
            r->as.return_val.value = obj->as.return_val.value ? object_clone(obj->as.return_val.value) : NULL;
            return r;
        }
        case OBJ_ERROR: {
            Object* e = object_new(OBJ_ERROR);
            e->as.error.message = strdup(obj->as.error.message);
            return e;
        }
        case OBJ_MODULE: {
            /* Fresh shell sharing the module env (env is owned by the
             * original and never freed through the clone). Export-list
             * strings are shared the same way; free them only in the
             * owning object (ref_count guards immutable shells). */
            Object* c = object_module_new(obj->as.module.name, obj->as.module.env);
            c->as.module.pub_names = obj->as.module.pub_names;
            c->as.module.pub_count = obj->as.module.pub_count;
            c->as.module.strict_pub = obj->as.module.strict_pub;
            obj->as.module.pub_names = NULL;   /* ownership moves to the clone */
            obj->as.module.pub_count = 0;
            obj->as.module.strict_pub = 0;
            return c;
        }
        case OBJ_MAP: {
            Object* m = object_map_new();
            for (int i = 0; i < obj->as.map.count; i++) {
                map_set(m, obj->as.map.keys[i], object_clone(obj->as.map.values[i]));
            }
            return m;
        }
        case OBJ_NATIVE:
            /* Fresh shell sharing the payload; native payloads are released
             * only via explicit .close(), never by object_free. */
            return object_native_new(obj->as.native.def, obj->as.native.payload);
        default: return obj;
    }
}

void object_free(Object* obj) {
    if (!obj) return;
    /* Immortal singletons are never released. */
    if (obj == &g_null_singleton || obj == &g_true_singleton ||
        obj == &g_false_singleton) {
        return;
    }
    /* Reference counting: shared objects (arrays/maps bound to several
     * names, native shells cloned per call) are released only when the
     * last reference drops. */
    if (obj->ref_count > 1) {
        obj->ref_count--;
        return;
    }
    switch (obj->type) {
        case OBJ_STRING:
            free(obj->as.string_val);
            break;
        case OBJ_ARRAY:
            for (int i = 0; i < obj->as.array.count; i++) {
                object_free(obj->as.array.elements[i]);
            }
            free(obj->as.array.elements);
            break;
        case OBJ_RETURN:
            object_free(obj->as.return_val.value);
            break;
        case OBJ_ERROR:
            free(obj->as.error.message);
            break;
        case OBJ_BUILTIN:
            free(obj->as.builtin.name);
            break;
        case OBJ_MAP:
            for (int i = 0; i < obj->as.map.count; i++) {
                free(obj->as.map.keys[i]);
                object_free(obj->as.map.values[i]);
            }
            free(obj->as.map.keys);
            free(obj->as.map.values);
            break;
        case OBJ_NATIVE:
            /* Native handles (server, connection, request/response) are
             * shared process-lifetime resources. Their payloads are owned
             * by the native module that created them and are released only
             * via explicit .close()/.shutdown() calls. object_free releases
             * only the Object shell. */
            break;
        case OBJ_CLASS:
            free(obj->as.class_data.name);
            for (int i = 0; i < obj->as.class_data.method_count; i += 2) {
                object_free(obj->as.class_data.methods[i]);
                object_free(obj->as.class_data.methods[i + 1]);
            }
            free(obj->as.class_data.methods);
            break;
        case OBJ_INSTANCE:
            free(obj->as.instance.class_name);
            for (int i = 0; i < obj->as.instance.field_count; i += 2) {
                object_free(obj->as.instance.fields[i]);
                object_free(obj->as.instance.fields[i + 1]);
            }
            free(obj->as.instance.fields);
            break;
        case OBJ_MODULE:
            /* Module env is shared — do not free here. */
            free(obj->as.module.name);
            if (obj->as.module.pub_names) {
                for (int i = 0; i < obj->as.module.pub_count; i++) {
                    free(obj->as.module.pub_names[i]);
                }
                free(obj->as.module.pub_names);
            }
            break;
        case OBJ_FUNCTION:
            /* Release the captured environment reference (env lifetime is
             * reference-counted; the scope chain dies with the last
             * closure that captured it). */
            env_release(obj->as.function.env);
            break;
        default:
            break;
    }
    /* Recycle the shell through the per-thread pool. */
    if (g_obj_pool_len < OBJ_POOL_MAX) {
        memcpy(&obj->as, &g_obj_pool, sizeof(g_obj_pool));
        g_obj_pool = obj;
        g_obj_pool_len++;
    } else {
        free(obj);
    }
}

const char* object_type_name(ObjectType type) {
    switch (type) {
        case OBJ_NULL: return "null";
        case OBJ_INT: return "int";
        case OBJ_FLOAT: return "float";
        case OBJ_STRING: return "string";
        case OBJ_BOOLEAN: return "boolean";
        case OBJ_ARRAY: return "array";
        case OBJ_FUNCTION: return "function";
        case OBJ_BUILTIN: return "builtin";
        case OBJ_RETURN: return "return";
        case OBJ_ERROR: return "error";
        case OBJ_BREAK: return "break";
        case OBJ_CONTINUE: return "continue";
        case OBJ_CLASS: return "class";
        case OBJ_INSTANCE: return "instance";
        case OBJ_MODULE: return "module";
        case OBJ_MAP: return "map";
        case OBJ_NATIVE: return "native";
        default: return "unknown";
    }
}

/* Recursively render an Object as a Mozhi literal string. Returns malloc'd
 * memory. Used by echo/print, string() and the REPL. */
static void display_append(char** buf, int* len, int* cap, const char* s) {
    int slen = (int)strlen(s);
    if (*len + slen + 1 > *cap) {
        while (*len + slen + 1 > *cap) *cap = *cap < 64 ? 64 : *cap * 2;
        *buf = static_cast<char*>(realloc(*buf, *cap));
    }
    memcpy(*buf + *len, s, slen);
    *len += slen;
    (*buf)[*len] = 0;
}

static void display_object(char** buf, int* len, int* cap, Object* obj) {
    char tmp[64];
    if (!obj) { display_append(buf, len, cap, "null"); return; }
    switch (obj->type) {
        case OBJ_NULL: display_append(buf, len, cap, "null"); break;
        case OBJ_INT:
            snprintf(tmp, sizeof(tmp), "%lld", obj->as.int_val);
            display_append(buf, len, cap, tmp);
            break;
        case OBJ_FLOAT: {
            /* Integral floats print with an explicit ".0" (Python-style)
             * so large values are never misleadingly shown as 5e+11. */
            double fv = obj->as.float_val;
            if (fv == floor(fv) && fabs(fv) < 1e15) {
                snprintf(tmp, sizeof(tmp), "%.1f", fv);
            } else {
                snprintf(tmp, sizeof(tmp), "%g", fv);
            }
            display_append(buf, len, cap, tmp);
            break;
        }
        case OBJ_BOOLEAN:
            display_append(buf, len, cap, obj->as.bool_val ? "true" : "false");
            break;
        case OBJ_STRING:
            display_append(buf, len, cap, obj->as.string_val);
            break;
        case OBJ_ARRAY: {
            display_append(buf, len, cap, "[");
            for (int i = 0; i < obj->as.array.count; i++) {
                if (i > 0) display_append(buf, len, cap, ", ");
                display_object(buf, len, cap, obj->as.array.elements[i]);
            }
            display_append(buf, len, cap, "]");
            break;
        }
        case OBJ_MAP: {
            display_append(buf, len, cap, "{");
            for (int i = 0; i < obj->as.map.count; i++) {
                if (i > 0) display_append(buf, len, cap, ", ");
                display_append(buf, len, cap, obj->as.map.keys[i]);
                display_append(buf, len, cap, ": ");
                Object* v = obj->as.map.values[i];
                if (v && v->type == OBJ_STRING) {
                    display_append(buf, len, cap, "\"");
                    display_append(buf, len, cap, v->as.string_val);
                    display_append(buf, len, cap, "\"");
                } else {
                    display_object(buf, len, cap, v);
                }
            }
            display_append(buf, len, cap, "}");
            break;
        }
        case OBJ_FUNCTION:
        case OBJ_BUILTIN:
            display_append(buf, len, cap, "<function>");
            break;
        case OBJ_MODULE:
            display_append(buf, len, cap, "<module ");
            display_append(buf, len, cap, obj->as.module.name);
            display_append(buf, len, cap, ">");
            break;
        case OBJ_NATIVE:
            display_append(buf, len, cap, "<native ");
            display_append(buf, len, cap,
                           obj->as.native.def && obj->as.native.def->kind
                               ? obj->as.native.def->kind : "object");
            display_append(buf, len, cap, ">");
            break;
        case OBJ_CLASS:
            display_append(buf, len, cap, "<class ");
            display_append(buf, len, cap, obj->as.class_data.name);
            display_append(buf, len, cap, ">");
            break;
        case OBJ_INSTANCE:
            display_append(buf, len, cap, "<instance of ");
            display_append(buf, len, cap, obj->as.instance.class_name);
            display_append(buf, len, cap, ">");
            break;
        default:
            display_append(buf, len, cap, "<object>");
            break;
    }
}

char* object_to_display_string(Object* obj) {
    int cap = 64;
    int len = 0;
    char* buf = static_cast<char*>(malloc(cap));
    buf[0] = 0;
    display_object(&buf, &len, &cap, obj);
    return buf;
}

static Object* builtin_len(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    Object* val = elems[0];
    if (val->type == OBJ_ARRAY) {
        return object_int_new(val->as.array.count);
    }
    if (val->type == OBJ_STRING) {
        return object_int_new((int)strlen(val->as.string_val));
    }
    return object_error_new("Argument must be array or string");
}

static Object* builtin_print(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    for (int i = 0; i < args->as.array.count; i++) {
        if (i > 0) printf(" ");
        switch (elems[i]->type) {
            case OBJ_ARRAY:
            case OBJ_MAP: {
                char* s = object_to_display_string(elems[i]);
                printf("%s", s);
                free(s);
                break;
            }
            default: {
                char* s = object_to_display_string(elems[i]);
                printf("%s", s);
                free(s);
                break;
            }
        }
    }
    printf("\n");
    return object_null_new();
}

static Object* builtin_input(Object* args) {
    char buf[1024];
    if (args && args->as.array.count > 0) {
        Object** elems = (Object**)args->as.array.elements;
        if (elems[0]->type == OBJ_STRING) {
            printf("%s", elems[0]->as.string_val);
        }
    }
    if (fgets(buf, sizeof(buf), stdin)) {
        buf[strcspn(buf, "\n")] = 0;
        return object_string_new(buf);
    }
    return object_null_new();
}

static Object* builtin_typeof(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    return object_string_new(object_type_name(elems[0]->type));
}

/* v3.20 evolution fix: double -> int64 conversion clamped to the int64 range.
 * The previous (int) casts truncated every value beyond 32 bits, so
 * int("4294967296") returned 0, string(4294967296) returned "0" and
 * floor/ceil/round/min/max/clamp silently wrapped large integers. The
 * Mozhi-written interchange writer (selfhost/frontend mir.mz) serializes
 * constants through string(), so this truncation was visible as wrong MIR
 * output (found by the native-backend differential benchmark, LCG workload:
 * the modulus 2^32 reached the backend as literal 0). */
static long long mz_d2ll(double v) {
    if (v >= 9223372036854775807.0) return 9223372036854775807LL;
    if (v <= -9223372036854775808.0) return (-9223372036854775807LL - 1);
    return (long long)v;
}

static Object* builtin_to_int(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    switch (elems[0]->type) {
        case OBJ_INT: return object_int_new(elems[0]->as.int_val);
        case OBJ_FLOAT: return object_int_new(mz_d2ll(elems[0]->as.float_val));
        case OBJ_STRING: {
            /* v3.20: strtoll (64-bit) replaces the 32-bit atoi; the
             * Mozhi-written parser documents strtoll semantics. */
            char* end = NULL;
            long long r = strtoll(elems[0]->as.string_val, &end, 10);
            if (end == elems[0]->as.string_val) return object_int_new(0);
            return object_int_new(r);
        }
        case OBJ_BOOLEAN: return object_int_new(elems[0]->as.bool_val);
        default: return object_error_new("Cannot convert to int");
    }
}

static Object* builtin_to_float(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    switch (elems[0]->type) {
        case OBJ_INT: return object_float_new((double)elems[0]->as.int_val);
        case OBJ_FLOAT: return object_float_new(elems[0]->as.float_val);
        case OBJ_STRING: return object_float_new(atof(elems[0]->as.string_val));
        default: return object_error_new("Cannot convert to float");
    }
}

static Object* builtin_to_string(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    switch (elems[0]->type) {
        case OBJ_ARRAY:
        case OBJ_MAP: {
            char* s = object_to_display_string(elems[0]);
            Object* out = object_string_new(s);
            free(s);
            return out;
        }
    }
    char buf[256];
    switch (elems[0]->type) {
        case OBJ_INT: snprintf(buf, sizeof(buf), "%lld", elems[0]->as.int_val); break;
        case OBJ_FLOAT: snprintf(buf, sizeof(buf), "%g", elems[0]->as.float_val); break;
        case OBJ_STRING: return object_string_new(elems[0]->as.string_val);
        case OBJ_BOOLEAN: snprintf(buf, sizeof(buf), "%s", elems[0]->as.bool_val ? "true" : "false"); break;
        case OBJ_NULL: return object_string_new("null");
        default: return object_error_new("Cannot convert to string");
    }
    return object_string_new(buf);
}

static Object* builtin_push(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("Expected 2 arguments: array, value");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_ARRAY) {
        return object_error_new("First argument must be array");
    }
    Object* arr = elems[0];
    int new_count = arr->as.array.count + 1;
    Object** new_elements = static_cast<Object**>(realloc(arr->as.array.elements, sizeof(Object*) * new_count));
    new_elements[new_count - 1] = object_clone(elems[1]);
    arr->as.array.elements = new_elements;
    arr->as.array.count = new_count;
    return object_null_new();
}

static Object* builtin_pop(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument: array");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_ARRAY || elems[0]->as.array.count == 0) {
        return object_error_new("Argument must be non-empty array");
    }
    Object* arr = elems[0];
    Object* last = arr->as.array.elements[arr->as.array.count - 1];
    arr->as.array.count--;
    if (arr->as.array.count == 0) {
        free(arr->as.array.elements);
        arr->as.array.elements = NULL;
    }
    return last;
}

static Object* builtin_string_join(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("Expected 2 arguments: array, separator");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_ARRAY || elems[1]->type != OBJ_STRING) {
        return object_error_new("Arguments must be (array, string)");
    }
    Object* arr = elems[0];
    const char* sep = elems[1]->as.string_val;
    int total_len = 0;
    for (int i = 0; i < arr->as.array.count; i++) {
        if (arr->as.array.elements[i]->type == OBJ_STRING) {
            total_len += strlen(arr->as.array.elements[i]->as.string_val);
        }
        if (i < arr->as.array.count - 1) {
            total_len += strlen(sep);
        }
    }
    char* result = static_cast<char*>(malloc(total_len + 1));
    result[0] = 0;
    for (int i = 0; i < arr->as.array.count; i++) {
        if (arr->as.array.elements[i]->type == OBJ_STRING) {
            strcat(result, arr->as.array.elements[i]->as.string_val);
        }
        if (i < arr->as.array.count - 1) {
            strcat(result, sep);
        }
    }
    Object* str = object_string_new(result);
    free(result);
    return str;
}

/* string.slice(start [, end]) — returns substring from start to end (exclusive).
 * If end is omitted, returns substring from start to end of string.
 * Negative indices count from the end. */
static Object* builtin_string_slice(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("slice requires at least 2 args (string, start [, end])");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("slice: first argument must be a string");
    }
    const char* s = elems[0]->as.string_val;
    int slen = strlen(s);
    int start = 0;
    if (elems[1]->type == OBJ_INT) start = elems[1]->as.int_val;
    else if (elems[1]->type == OBJ_FLOAT) start = (int)elems[1]->as.float_val;
    else return object_error_new("slice: start must be int");

    /* Negative start counts from end */
    if (start < 0) start = slen + start;
    if (start < 0) start = 0;
    if (start > slen) start = slen;

    int end = slen;
    if (args->as.array.count >= 3) {
        if (elems[2]->type == OBJ_INT) end = elems[2]->as.int_val;
        else if (elems[2]->type == OBJ_FLOAT) end = (int)elems[2]->as.float_val;
        else return object_error_new("slice: end must be int");
        if (end < 0) end = slen + end;
        if (end < 0) end = 0;
        if (end > slen) end = slen;
    }
    if (end < start) end = start;
    int newlen = end - start;
    char* buf = static_cast<char*>(malloc(newlen + 1));
    memcpy(buf, s + start, newlen);
    buf[newlen] = 0;
    Object* result = object_string_new(buf);
    free(buf);
    return result;
}

/* string.index(sub) — returns the index of the first occurrence of sub,
 * or -1 if not found. */
static Object* builtin_string_index(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("index requires 2 args (string, substring)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING || elems[1]->type != OBJ_STRING) {
        return object_error_new("index: both arguments must be strings");
    }
    const char* haystack = elems[0]->as.string_val;
    const char* needle = elems[1]->as.string_val;
    const char* p = strstr(haystack, needle);
    if (!p) return object_int_new(-1);
    return object_int_new((int)(p - haystack));
}

/* char(n) — single-character string from a byte value 0..127.
 * Byte-oriented by design: packages use it for control characters
 * (ANSI escapes), base64 alphabets and hex tables. Values above 127
 * are rejected so callers cannot accidentally produce invalid UTF-8. */
static Object* builtin_char(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("char requires 1 argument (code 0..127)");
    }
    Object** elems = (Object**)args->as.array.elements;
    long code = -1;
    if (elems[0]->type == OBJ_INT) code = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) code = (long)elems[0]->as.float_val;
    else return object_error_new("char: argument must be an int code 0..127");
    if (code < 0 || code > 127) {
        char emsg[96];
        snprintf(emsg, sizeof(emsg),
                 "char: code must be in range 0..127 (byte-oriented; got %ld)", code);
        return object_error_new(emsg);
    }
    char buf[2] = { (char)code, 0 };
    return object_string_new(buf);
}

/* ord(s[, i]) — byte value (0..255) of the character at index i (default 0).
 * Pairs with char() for encoding/decoding work. */
static Object* builtin_ord(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("ord requires at least 1 argument (string [, index])");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("ord: first argument must be a string");
    }
    const char* s = elems[0]->as.string_val;
    int slen = strlen(s);
    long idx = 0;
    if (args->as.array.count >= 2) {
        if (elems[1]->type == OBJ_INT) idx = elems[1]->as.int_val;
        else if (elems[1]->type == OBJ_FLOAT) idx = (long)elems[1]->as.float_val;
        else return object_error_new("ord: index must be an int");
    }
    if (idx < 0 || idx >= slen) {
        return object_error_new("ord: index out of range");
    }
    return object_int_new((int)(unsigned char)s[idx]);
}

static Object* builtin_sqrt(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(sqrt(val));
}

static Object* builtin_abs(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type == OBJ_INT) {
        long long v = elems[0]->as.int_val;
        if (v == (-0x7fffffffffffffffLL - 1)) return object_float_new(fabs((double)v)); /* -2^63: promote */
        return object_int_new(v < 0 ? -v : v);
    }
    if (elems[0]->type == OBJ_FLOAT) return object_float_new(fabs(elems[0]->as.float_val));
    return object_error_new("Argument must be number");
}

static Object* builtin_floor(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_int_new(mz_d2ll(floor(val)));
}

static Object* builtin_ceil(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_int_new(mz_d2ll(ceil(val)));
}

/* round(x) -> nearest integer */
static Object* builtin_round(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) return object_int_new(elems[0]->as.int_val);
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_int_new(mz_d2ll(round(val)));
}

/* min(a, b) -> smaller number */
static Object* builtin_min(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("Expected 2 arguments");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_INT && elems[0]->type != OBJ_FLOAT) return object_error_new("Argument must be number");
    if (elems[1]->type != OBJ_INT && elems[1]->type != OBJ_FLOAT) return object_error_new("Argument must be number");
    double a = (elems[0]->type == OBJ_INT) ? elems[0]->as.int_val : elems[0]->as.float_val;
    double b = (elems[1]->type == OBJ_INT) ? elems[1]->as.int_val : elems[1]->as.float_val;
    double r = a < b ? a : b;
    if (a == floor(a) && b == floor(b) && (elems[0]->type == OBJ_INT || elems[1]->type == OBJ_INT)) {
        return object_int_new(mz_d2ll(r));
    }
    return object_float_new(r);
}

/* max(a, b) -> larger number */
static Object* builtin_max(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("Expected 2 arguments");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_INT && elems[0]->type != OBJ_FLOAT) return object_error_new("Argument must be number");
    if (elems[1]->type != OBJ_INT && elems[1]->type != OBJ_FLOAT) return object_error_new("Argument must be number");
    double a = (elems[0]->type == OBJ_INT) ? elems[0]->as.int_val : elems[0]->as.float_val;
    double b = (elems[1]->type == OBJ_INT) ? elems[1]->as.int_val : elems[1]->as.float_val;
    double r = a > b ? a : b;
    if (a == floor(a) && b == floor(b) && (elems[0]->type == OBJ_INT || elems[1]->type == OBJ_INT)) {
        return object_int_new(mz_d2ll(r));
    }
    return object_float_new(r);
}

/* clamp(x, lo, hi) -> x bounded to [lo, hi] */
static Object* builtin_clamp(Object* args) {
    if (!args || args->as.array.count < 3) {
        return object_error_new("Expected 3 arguments: value, lo, hi");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_INT && elems[0]->type != OBJ_FLOAT) return object_error_new("Value must be number");
    if (elems[1]->type != OBJ_INT && elems[1]->type != OBJ_FLOAT) return object_error_new("lo must be number");
    if (elems[2]->type != OBJ_INT && elems[2]->type != OBJ_FLOAT) return object_error_new("hi must be number");
    double v = (elems[0]->type == OBJ_INT) ? elems[0]->as.int_val : elems[0]->as.float_val;
    double lo = (elems[1]->type == OBJ_INT) ? elems[1]->as.int_val : elems[1]->as.float_val;
    double hi = (elems[2]->type == OBJ_INT) ? elems[2]->as.int_val : elems[2]->as.float_val;
    double r = v < lo ? lo : (v > hi ? hi : v);
    if (elems[0]->type == OBJ_INT) return object_int_new(mz_d2ll(r));
    return object_float_new(r);
}

/* Trigonometric functions */
static Object* builtin_sin(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(sin(val));
}

static Object* builtin_cos(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(cos(val));
}

static Object* builtin_tan(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(tan(val));
}

static Object* builtin_asin(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(asin(val));
}

static Object* builtin_acos(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(acos(val));
}

static Object* builtin_atan(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(atan(val));
}

static Object* builtin_atan2(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("Expected 2 arguments");
    }
    Object** elems = (Object**)args->as.array.elements;
    double y = 0, x = 0;
    if (elems[0]->type == OBJ_INT) y = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) y = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    if (elems[1]->type == OBJ_INT) x = elems[1]->as.int_val;
    else if (elems[1]->type == OBJ_FLOAT) x = elems[1]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(atan2(y, x));
}

static Object* builtin_pow_fn(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("Expected 2 arguments");
    }
    Object** elems = (Object**)args->as.array.elements;
    double base = 0, exp = 0;
    if (elems[0]->type == OBJ_INT) base = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) base = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    if (elems[1]->type == OBJ_INT) exp = elems[1]->as.int_val;
    else if (elems[1]->type == OBJ_FLOAT) exp = elems[1]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(pow(base, exp));
}

static Object* builtin_exp_fn(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    return object_float_new(exp(val));
}

static Object* builtin_log_fn(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    if (val <= 0) return object_error_new("log: argument must be positive");
    return object_float_new(log(val));
}

static Object* builtin_log10_fn(Object* args) {
    if (!args || args->as.array.count == 0) {
        return object_error_new("Expected 1 argument");
    }
    Object** elems = (Object**)args->as.array.elements;
    double val = 0;
    if (elems[0]->type == OBJ_INT) val = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) val = elems[0]->as.float_val;
    else return object_error_new("Argument must be number");
    if (val <= 0) return object_error_new("log10: argument must be positive");
    return object_float_new(log10(val));
}

/* ===== Networking Builtins ===== */

#ifndef MOZHI_NO_NETWORK

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>      /* gethostbyname (musl: not pulled in transitively) */
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <time.h>
#endif

/* HTTP GET request — returns response body as string */
static Object* builtin_http_get(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    if (args->as.array.count < 1 || elems[0]->type != OBJ_STRING) {
        return object_error_new("http_get requires a URL string");
    }
    
    char* url = elems[0]->as.string_val;
    
    /* Parse URL: http://host:port/path */
    char host[256] = {0};
    char path[256] = {0};
    int port = 80;
    
    if (strncmp(url, "http://", 7) == 0) {
        url += 7;
    }
    
    char* slash = strchr(url, '/');
    if (slash) {
        int hostlen = slash - url;
        if (hostlen >= 256) hostlen = 255;
        memcpy(host, url, hostlen);
        host[hostlen] = 0;
        strncpy(path, slash, 255);
    } else {
        strncpy(host, url, 255);
        strcpy(path, "/");
    }
    
    /* Check for port */
    char* colon = strchr(host, ':');
    if (colon) {
        *colon = 0;
        port = atoi(colon + 1);
    }
    
    /* Resolve hostname */
    struct hostent* server = gethostbyname(host);
    if (!server) {
        return object_error_new("DNS resolution failed");
    }
    
    /* Create socket */
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        return object_error_new("Socket creation failed");
    }
    
    /* Connect */
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    memcpy(&addr.sin_addr, server->h_addr_list[0], server->h_length);
    
    if (connect(sockfd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(sockfd);
        return object_error_new("Connection failed");
    }
    
    /* Send HTTP request */
    char request[512];
    snprintf(request, sizeof(request), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: Mozhi/2.0\r\n\r\n", path, host);
    send(sockfd, request, strlen(request), 0);
    
    /* Read response */
    char* response = static_cast<char*>(malloc(65536));
    int total = 0;
    int n;
    while ((n = recv(sockfd, response + total, 65536 - total - 1, 0)) > 0) {
        total += n;
        if (total >= 65535) break;
    }
    response[total] = 0;
    close(sockfd);
    
    /* Find body (after \r\n\r\n) */
    char* body = strstr(response, "\r\n\r\n");
    if (body) {
        body += 4;
        Object* result = object_string_new(body);
        free(response);
        return result;
    }
    
    Object* result = object_string_new(response);
    free(response);
    return result;
}

/* Create a TCP server socket — returns file descriptor as int */
static Object* builtin_server_listen(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    if (args->as.array.count < 1 || elems[0]->type != OBJ_INT) {
        return object_error_new("server_listen requires a port number");
    }
    int port = elems[0]->as.int_val;
    
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        return object_error_new("Socket creation failed");
    }
    
    int opt = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    
    if (bind(sockfd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(sockfd);
        return object_error_new("Bind failed");
    }
    
    listen(sockfd, 5);
    return object_int_new(sockfd);
}

/* Accept a connection — returns client fd as int */
static Object* builtin_server_accept(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    if (args->as.array.count < 1 || elems[0]->type != OBJ_INT) {
        return object_error_new("server_accept requires a socket fd");
    }
    int sockfd = elems[0]->as.int_val;
    
    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);
    int clientfd = accept(sockfd, (struct sockaddr*)&client_addr, &client_len);
    
    if (clientfd < 0) {
        return object_error_new("Accept failed");
    }
    return object_int_new(clientfd);
}

/* Read data from a socket — returns string */
static Object* builtin_socket_recv(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    if (args->as.array.count < 1 || elems[0]->type != OBJ_INT) {
        return object_error_new("socket_recv requires a socket fd");
    }
    int sockfd = elems[0]->as.int_val;
    
    char buf[4096];
    int n = recv(sockfd, buf, sizeof(buf) - 1, 0);
    if (n < 0) {
        return object_error_new("Recv failed");
    }
    if (n == 0) {
        return object_string_new("");
    }
    buf[n] = 0;
    return object_string_new(buf);
}

/* Send data to a socket — returns bytes sent */
static Object* builtin_socket_send(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    if (args->as.array.count < 2 || elems[0]->type != OBJ_INT || elems[1]->type != OBJ_STRING) {
        return object_error_new("socket_send requires (fd, data)");
    }
    int sockfd = elems[0]->as.int_val;
    char* data = elems[1]->as.string_val;
    
    int n = send(sockfd, data, strlen(data), 0);
    return object_int_new(n);
}

/* Close a socket */
static Object* builtin_socket_close(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    if (args->as.array.count < 1 || elems[0]->type != OBJ_INT) {
        return object_error_new("socket_close requires a socket fd");
    }
    close(elems[0]->as.int_val);
    return object_null_new();
}

/* Sleep for N seconds */
static Object* builtin_sleep(Object* args) {
    Object** elems = (Object**)args->as.array.elements;
    if (args->as.array.count < 1) return object_null_new();
    double secs = 0;
    if (elems[0]->type == OBJ_INT) secs = elems[0]->as.int_val;
    else if (elems[0]->type == OBJ_FLOAT) secs = elems[0]->as.float_val;
    
    #ifdef _WIN32
    Sleep((int)(secs * 1000));
    #else
    struct timespec ts;
    ts.tv_sec = (int)secs;
    ts.tv_nsec = (int)((secs - (int)secs) * 1000000000);
    nanosleep(&ts, NULL);
    #endif
    return object_null_new();
}

#else  /* MOZHI_NO_NETWORK — stubs for platforms without networking */

static Object* builtin_http_get(Object* args) { return object_error_new("Networking not available"); }
static Object* builtin_server_listen(Object* args) { return object_error_new("Networking not available"); }
static Object* builtin_server_accept(Object* args) { return object_error_new("Networking not available"); }
static Object* builtin_socket_recv(Object* args) { return object_error_new("Networking not available"); }
static Object* builtin_socket_send(Object* args) { return object_error_new("Networking not available"); }
static Object* builtin_socket_close(Object* args) { return object_null_new(); }
static Object* builtin_sleep(Object* args) { return object_null_new(); }

#endif /* MOZHI_NO_NETWORK */

/* ============================================================
 * File I/O Builtins
 * ============================================================ */

/* read_file(path) → string with file contents */
static Object* builtin_read_file(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("read_file requires 1 argument (path)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("read_file: path must be a string");
    }
    const char* path = elems[0]->as.string_val;
    FILE* f = fopen(path, "rb");
    if (!f) {
        char err[512];
        snprintf(err, sizeof(err), "read_file: cannot open '%s'", path);
        return object_error_new(err);
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = static_cast<char*>(malloc(size + 1));
    size_t rd = fread(buf, 1, size, f);
    buf[rd] = 0;
    fclose(f);
    Object* result = object_string_new(buf);
    free(buf);
    return result;
}

/* write_file(path, content) → null (writes content to file) */
static Object* builtin_write_file(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("write_file requires 2 arguments (path, content)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING || elems[1]->type != OBJ_STRING) {
        return object_error_new("write_file: path and content must be strings");
    }
    FILE* f = fopen(elems[0]->as.string_val, "wb");
    if (!f) {
        char err[512];
        snprintf(err, sizeof(err), "write_file: cannot open '%s' for writing", elems[0]->as.string_val);
        return object_error_new(err);
    }
    const char* content = elems[1]->as.string_val;
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    return object_null_new();
}

/* file_exists(path) → boolean */
static Object* builtin_file_exists(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_boolean_new(0);
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) return object_boolean_new(0);
    struct stat st;
    return object_boolean_new(stat(elems[0]->as.string_val, &st) == 0);
}

/* list_dir(path) → array of file names */
static Object* builtin_list_dir(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("list_dir requires 1 argument (path)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("list_dir: path must be a string");
    }
    const char* path = elems[0]->as.string_val;
#ifdef _WIN32
    return object_error_new("list_dir not supported on Windows");
#else
    DIR* d = opendir(path);
    if (!d) {
        char err[512];
        snprintf(err, sizeof(err), "list_dir: cannot open '%s'", path);
        return object_error_new(err);
    }
    /* First count entries */
    int count = 0;
    struct dirent* entry;
    while ((entry = readdir(d)) != NULL) count++;
    closedir(d);

    d = opendir(path);
    Object* arr = object_array_new(count);
    Object** elems_out = (Object**)arr->as.array.elements;
    int i = 0;
    while ((entry = readdir(d)) != NULL && i < count) {
        elems_out[i++] = object_string_new(entry->d_name);
    }
    closedir(d);
    return arr;
#endif
}

/* ============================================================
 * System / Shell Builtins
 * ============================================================ */

/* run(command) → string (stdout of the command) */
static Object* builtin_run(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("run requires 1 argument (command)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("run: command must be a string");
    }
    const char* cmd = elems[0]->as.string_val;
    FILE* pipe = popen(cmd, "r");
    if (!pipe) {
        return object_error_new("run: failed to execute command");
    }
    /* Read all output */
    size_t cap = 4096;
    size_t len = 0;
    char* buf = static_cast<char*>(malloc(cap));
    char tmp[1024];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), pipe)) > 0) {
        if (len + n + 1 > cap) {
            while (len + n + 1 > cap) cap *= 2;
            buf = static_cast<char*>(realloc(buf, cap));
        }
        memcpy(buf + len, tmp, n);
        len += n;
    }
    buf[len] = 0;
    pclose(pipe);
    Object* result = object_string_new(buf);
    free(buf);
    return result;
}

/* run_mz(path) → runs a .mz file using the mozhi-interpreter */
static Object* builtin_run_mz(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("run_mz requires 1 argument (path)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("run_mz: path must be a string");
    }
    const char* path = elems[0]->as.string_val;
    char cmd[2048];
    /* Try 'mozhi-interpreter' first, then 'mozhi' */
    snprintf(cmd, sizeof(cmd), "mozhi-interpreter '%s' 2>&1 || mozhi '%s' 2>&1", path, path);
    FILE* pipe = popen(cmd, "r");
    if (!pipe) {
        return object_error_new("run_mz: failed to execute mozhi-interpreter");
    }
    size_t cap = 4096;
    size_t len = 0;
    char* buf = static_cast<char*>(malloc(cap));
    char tmp[1024];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), pipe)) > 0) {
        if (len + n + 1 > cap) {
            while (len + n + 1 > cap) cap *= 2;
            buf = static_cast<char*>(realloc(buf, cap));
        }
        memcpy(buf + len, tmp, n);
        len += n;
    }
    buf[len] = 0;
    pclose(pipe);
    Object* result = object_string_new(buf);
    free(buf);
    return result;
}

/* run_c(path) → compiles and runs a .c file */
static Object* builtin_run_c(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("run_c requires 1 argument (path)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("run_c: path must be a string");
    }
    const char* path = elems[0]->as.string_val;
    char cmd[4096];
    char outfile[512];
    snprintf(outfile, sizeof(outfile), "/tmp/mozhi_run_c_%d", (int)getpid());
    snprintf(cmd, sizeof(cmd), "gcc -O2 -o '%s' '%s' -lm 2>&1 && '%s' 2>&1; rm -f '%s'",
             outfile, path, outfile, outfile);
    Object* cmd_str = object_string_new(cmd);
    Object arg_array;
    arg_array.type = OBJ_ARRAY;
    arg_array.as.array.elements = &cmd_str;
    arg_array.as.array.count = 1;
    Object* result = builtin_run(&arg_array);
    return result;
}

/* run_cpp(path) → compiles and runs a .cpp file */
static Object* builtin_run_cpp(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("run_cpp requires 1 argument (path)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("run_cpp: path must be a string");
    }
    const char* path = elems[0]->as.string_val;
    char cmd[4096];
    char outfile[512];
    snprintf(outfile, sizeof(outfile), "/tmp/mozhi_run_cpp_%d", (int)getpid());
    snprintf(cmd, sizeof(cmd), "g++ -O2 -o '%s' '%s' -lm 2>&1 && '%s' 2>&1; rm -f '%s'",
             outfile, path, outfile, outfile);
    /* Use a temporary arg array */
    Object* cmd_str = object_string_new(cmd);
    Object arg_array;
    arg_array.type = OBJ_ARRAY;
    arg_array.as.array.elements = &cmd_str;
    arg_array.as.array.count = 1;
    Object* result = builtin_run(&arg_array);
    /* Note: cmd_str leaks here but that's acceptable for a builtin */
    return result;
}

/* run_py(path) → runs a Python file */
static Object* builtin_run_py(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("run_py requires 1 argument (path)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("run_py: path must be a string");
    }
    const char* path = elems[0]->as.string_val;
    char cmd[2048];
    snprintf(cmd, sizeof(cmd), "python3 '%s' 2>&1 || python '%s' 2>&1", path, path);
    Object* cmd_str = object_string_new(cmd);
    Object arg_array;
    arg_array.type = OBJ_ARRAY;
    arg_array.as.array.elements = &cmd_str;
    arg_array.as.array.count = 1;
    Object* result = builtin_run(&arg_array);
    return result;
}

/* run_sh(path) → runs a shell script */
static Object* builtin_run_sh(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("run_sh requires 1 argument (path)");
    }
    Object** elems = (Object**)args->as.array.elements;
    if (elems[0]->type != OBJ_STRING) {
        return object_error_new("run_sh: path must be a string");
    }
    const char* path = elems[0]->as.string_val;
    char cmd[2048];
    snprintf(cmd, sizeof(cmd), "bash '%s' 2>&1", path);
    Object* cmd_str = object_string_new(cmd);
    Object arg_array;
    arg_array.type = OBJ_ARRAY;
    arg_array.as.array.elements = &cmd_str;
    arg_array.as.array.count = 1;
    Object* result = builtin_run(&arg_array);
    return result;
}

/* ============================================================
 * Utility Builtins (time, env, fail, exit)
 * ============================================================ */

/* time() → unix epoch seconds (float); time_ms() → milliseconds (int) */
static Object* builtin_time(Object* args) {
    (void)args;
    return object_float_new((double)time(NULL));
}

static Object* builtin_time_ms(Object* args) {
    (void)args;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return object_int_new((int)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000));
}

static Object* builtin_clock_ms(Object* args) {
    (void)args;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return object_int_new((int)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000));
}

/* env(name) → environment variable value or null */
static Object* builtin_env(Object* args) {
    if (!args || args->as.array.count < 1 || args->as.array.elements[0]->type != OBJ_STRING) {
        return object_error_new("env requires 1 argument (name)");
    }
    const char* val = getenv(args->as.array.elements[0]->as.string_val);
    if (!val) return object_null_new();
    return object_string_new(val);
}

/* fail(message) → runtime error (used by the test framework) */
static Object* builtin_fail(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("fail: assertion failed");
    }
    Object** elems = (Object**)args->as.array.elements;
    char* msg = object_to_display_string(elems[0]);
    char buf[1024];
    snprintf(buf, sizeof(buf), "FAIL: %s", msg);
    free(msg);
    return object_error_new(buf);
}

/* exit([code]) → terminate the process */
static Object* builtin_exit(Object* args) {
    int code = 0;
    if (args && args->as.array.count >= 1 && args->as.array.elements[0]->type == OBJ_INT) {
        code = args->as.array.elements[0]->as.int_val;
    }
    fflush(stdout);
    exit(code);
    return object_null_new();   /* unreachable */
}

/* ============================================================
 * Test Assertion Builtins (used by `mozhi test` and std/testing)
 * ============================================================ */

static char* describe_value(Object* v) {
    char* base = object_to_display_string(v);
    if (v && v->type == OBJ_STRING) {
        char* quoted = static_cast<char*>(malloc(strlen(base) + 3));
        sprintf(quoted, "\"%s\"", base);
        free(base);
        return quoted;
    }
    return base;
}

/* assert(cond[, message]) */
static Object* builtin_assert(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("FAIL: assert requires a condition");
    }
    Object** elems = (Object**)args->as.array.elements;
    int truthy = 0;
    Object* v = elems[0];
    if (v->type == OBJ_BOOLEAN) truthy = v->as.bool_val;
    else if (v->type == OBJ_INT) truthy = v->as.int_val != 0;
    else if (v->type == OBJ_FLOAT) truthy = v->as.float_val != 0;
    else if (v->type == OBJ_STRING) truthy = strlen(v->as.string_val) > 0;
    else if (v->type == OBJ_NULL) truthy = 0;
    else truthy = 1;

    if (!truthy) {
        char buf[1024];
        if (args->as.array.count >= 2 && elems[1]->type == OBJ_STRING) {
            snprintf(buf, sizeof(buf), "FAIL: %s", elems[1]->as.string_val);
        } else {
            snprintf(buf, sizeof(buf), "FAIL: assertion failed");
        }
        return object_error_new(buf);
    }
    return object_null_new();
}

/* assert_eq(actual, expected[, message]) */
static Object* builtin_assert_eq(Object* args) {
    if (!args || args->as.array.count < 2) {
        return object_error_new("FAIL: assert_eq requires 2 arguments");
    }
    Object** elems = (Object**)args->as.array.elements;
    Object* a = elems[0];
    Object* b = elems[1];
    int equal = 0;
    if (a->type == b->type) {
        switch (a->type) {
            case OBJ_NULL: equal = 1; break;
            case OBJ_INT: equal = a->as.int_val == b->as.int_val; break;
            case OBJ_FLOAT: equal = a->as.float_val == b->as.float_val; break;
            case OBJ_STRING: equal = strcmp(a->as.string_val, b->as.string_val) == 0; break;
            case OBJ_BOOLEAN: equal = a->as.bool_val == b->as.bool_val; break;
            default: equal = a == b; break;
        }
    } else if ((a->type == OBJ_INT && b->type == OBJ_FLOAT) || (a->type == OBJ_FLOAT && b->type == OBJ_INT)) {
        double x = a->type == OBJ_INT ? (double)a->as.int_val : a->as.float_val;
        double y = b->type == OBJ_INT ? (double)b->as.int_val : b->as.float_val;
        equal = x == y;
    }
    if (!equal) {
        char* sa = describe_value(a);
        char* sb = describe_value(b);
        char buf[1024];
        if (args->as.array.count >= 3 && elems[2]->type == OBJ_STRING) {
            snprintf(buf, sizeof(buf), "FAIL: %s (expected %s, got %s)",
                     elems[2]->as.string_val, sb, sa);
        } else {
            snprintf(buf, sizeof(buf), "FAIL: assert_eq (expected %s, got %s)", sb, sa);
        }
        free(sa); free(sb);
        return object_error_new(buf);
    }
    return object_null_new();
}

/* ---------- script arguments ----------
 * main.cpp stores the argv words that follow the script path here, so
 * scripts and CLI-facing packages (mz-click, mz-typer) can read them.
 * args() returns them as an array of strings; empty when unset (tests,
 * REPL, dev server). */
static char** g_script_args = NULL;
static int g_script_args_count = 0;

void object_set_script_args(int argc, char** argv) {
    g_script_args = argv;
    g_script_args_count = argc;
}

static Object* builtin_args(Object* args) {
    (void)args;
    Object* arr = object_array_new(g_script_args_count);
    for (int i = 0; i < g_script_args_count; i++) {
        arr->as.array.elements[i] = object_string_new(g_script_args[i]);
    }
    return arr;
}

/* assert_ne(a, b[, message]) */
static Object* builtin_assert_ne(Object* args) {
    Object* eq = builtin_assert_eq(args);
    if (eq->type == OBJ_ERROR) {
        /* they were unequal — that's what we want */
        object_free(eq);
        return object_null_new();
    }
    object_free(eq);
    char buf[1024];
    if (args && args->as.array.count >= 3 && args->as.array.elements[2]->type == OBJ_STRING) {
        snprintf(buf, sizeof(buf), "FAIL: %s (values are equal)", args->as.array.elements[2]->as.string_val);
    } else {
        snprintf(buf, sizeof(buf), "FAIL: assert_ne (values are equal)");
    }
    return object_error_new(buf);
}

/* assert_null(v[, message]) */
static Object* builtin_assert_null(Object* args) {
    if (!args || args->as.array.count < 1) {
        return object_error_new("FAIL: assert_null requires 1 argument");
    }
    Object* v = args->as.array.elements[0];
    if (!v || v->type == OBJ_NULL) return object_null_new();
    char buf[1024];
    char* s = describe_value(v);
    if (args->as.array.count >= 2 && args->as.array.elements[1]->type == OBJ_STRING) {
        snprintf(buf, sizeof(buf), "FAIL: %s (expected null, got %s)",
                 args->as.array.elements[1]->as.string_val, s);
    } else {
        snprintf(buf, sizeof(buf), "FAIL: assert_null (expected null, got %s)", s);
    }
    free(s);
    return object_error_new(buf);
}

Builtin builtins[] = {
    {"len", builtin_len},
    {"args", builtin_args},
    {"char", builtin_char},
    {"ord", builtin_ord},
    {"echo", builtin_print},
    {"print", builtin_print},
    {"input", builtin_input},
    {"typeof", builtin_typeof},
    {"int", builtin_to_int},
    {"float", builtin_to_float},
    {"string", builtin_to_string},
    {"push", builtin_push},
    {"pop", builtin_pop},
    {"join", builtin_string_join},
    {"slice", builtin_string_slice},
    {"index", builtin_string_index},
    {"sqrt", builtin_sqrt},
    {"abs", builtin_abs},
    {"floor", builtin_floor},
    {"ceil", builtin_ceil},
    {"round", builtin_round},
    {"min", builtin_min},
    {"max", builtin_max},
    {"clamp", builtin_clamp},
    {"sin", builtin_sin},
    {"cos", builtin_cos},
    {"tan", builtin_tan},
    {"asin", builtin_asin},
    {"acos", builtin_acos},
    {"atan", builtin_atan},
    {"atan2", builtin_atan2},
    {"pow", builtin_pow_fn},
    {"exp", builtin_exp_fn},
    {"log", builtin_log_fn},
    {"ln", builtin_log_fn},
    {"log10", builtin_log10_fn},
    {"http_get", builtin_http_get},
    {"server_listen", builtin_server_listen},
    {"server_accept", builtin_server_accept},
    {"socket_recv", builtin_socket_recv},
    {"socket_send", builtin_socket_send},
    {"socket_close", builtin_socket_close},
    {"sleep", builtin_sleep},
    /* File I/O */
    {"read_file", builtin_read_file},
    {"write_file", builtin_write_file},
    {"file_exists", builtin_file_exists},
    {"list_dir", builtin_list_dir},
    /* System / Shell */
    {"run", builtin_run},
    {"shell", builtin_run},
    {"run_mz", builtin_run_mz},
    {"run_c", builtin_run_c},
    {"run_cpp", builtin_run_cpp},
    {"run_py", builtin_run_py},
    {"run_sh", builtin_run_sh},
    /* Utilities */
    {"time", builtin_time},
    {"time_ms", builtin_time_ms},
    {"clock_ms", builtin_clock_ms},
    {"env", builtin_env},
    {"fail", builtin_fail},
    {"exit", builtin_exit},
    /* Test assertions */
    {"assert", builtin_assert},
    {"assert_eq", builtin_assert_eq},
    {"assert_ne", builtin_assert_ne},
    {"assert_null", builtin_assert_null},
};

int builtin_count = sizeof(builtins) / sizeof(builtins[0]);
