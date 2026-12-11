/*
 * mz_native.cpp — native module registry and shared helpers.
 *
 * Registered native modules: math, json, web, http, fs, db, template.
 * `import web` (or `import web from "mozhi-web"`) binds the module object
 * so members are accessed as web.create(), json.parse(), etc.
 */
#define _POSIX_C_SOURCE 200809L
#include "mz_modules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <pthread.h>

/* ================= shared helpers ================= */

int mz_argc(Object* args) {
    return args && args->type == OBJ_ARRAY ? args->as.array.count : 0;
}

Object* mz_arg_error(const char* fn, const char* msg) {
    char buf[512];
    snprintf(buf, sizeof(buf), "%s: %s", fn, msg);
    return object_error_new(buf);
}

const char* mz_arg_string(Object* args, int i) {
    if (!args || args->type != OBJ_ARRAY || i >= args->as.array.count) return NULL;
    Object* v = args->as.array.elements[i];
    return v && v->type == OBJ_STRING ? v->as.string_val : NULL;
}

double mz_arg_number(Object* args, int i, int* ok) {
    *ok = 0;
    if (!args || args->type != OBJ_ARRAY || i >= args->as.array.count) return 0;
    Object* v = args->as.array.elements[i];
    if (!v) return 0;
    if (v->type == OBJ_INT) { *ok = 1; return (double)v->as.int_val; }
    if (v->type == OBJ_FLOAT) { *ok = 1; return v->as.float_val; }
    return 0;
}

long long mz_arg_int(Object* args, int i, int* ok) {
    *ok = 0;
    if (!args || args->type != OBJ_ARRAY || i >= args->as.array.count) return 0;
    Object* v = args->as.array.elements[i];
    if (!v) return 0;
    if (v->type == OBJ_INT) { *ok = 1; return v->as.int_val; }
    if (v->type == OBJ_FLOAT) { *ok = 1; return (long long)v->as.float_val; }
    if (v->type == OBJ_BOOLEAN) { *ok = 1; return v->as.bool_val ? 1 : 0; }
    return 0;
}

Object* mz_arg_map(Object* args, int i) {
    if (!args || args->type != OBJ_ARRAY || i >= args->as.array.count) return NULL;
    Object* v = args->as.array.elements[i];
    return v && v->type == OBJ_MAP ? v : NULL;
}

Object* mz_arg_array(Object* args, int i) {
    if (!args || args->type != OBJ_ARRAY || i >= args->as.array.count) return NULL;
    Object* v = args->as.array.elements[i];
    return v && v->type == OBJ_ARRAY ? v : NULL;
}

char* mz_map_get_string(Object* map, const char* key) {
    Object* v = map_get(map, key);
    if (!v || v->type != OBJ_STRING) return NULL;
    return strdup(v->as.string_val);
}

long long mz_map_get_int(Object* map, const char* key, long long fallback) {
    Object* v = map_get(map, key);
    if (!v) return fallback;
    if (v->type == OBJ_INT) return v->as.int_val;
    if (v->type == OBJ_FLOAT) return (long long)v->as.float_val;
    if (v->type == OBJ_BOOLEAN) return v->as.bool_val;
    return fallback;
}

Object* mz_errorf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return object_error_new(buf);
}

char* mz_html_escape(const char* s) {
    if (!s) return strdup("");
    size_t cap = strlen(s) * 6 + 8;
    char* out = static_cast<char*>(malloc(cap));
    size_t o = 0;
    for (const char* p = s; *p; p++) {
        const char* rep = NULL;
        switch (*p) {
            case '&': rep = "&amp;"; break;
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '"': rep = "&quot;"; break;
            case '\'': rep = "&#39;"; break;
            default: break;
        }
        if (rep) {
            size_t rl = strlen(rep);
            memcpy(out + o, rep, rl);
            o += rl;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = 0;
    return out;
}

char* mz_json_escape(const char* s) {
    if (!s) return strdup("");
    size_t cap = strlen(s) * 6 + 8;
    char* out = static_cast<char*>(malloc(cap));
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        unsigned char c = *p;
        switch (c) {
            case '"':  out[o++] = '\\'; out[o++] = '"'; break;
            case '\\': out[o++] = '\\'; out[o++] = '\\'; break;
            case '\n': out[o++] = '\\'; out[o++] = 'n'; break;
            case '\r': out[o++] = '\\'; out[o++] = 'r'; break;
            case '\t': out[o++] = '\\'; out[o++] = 't'; break;
            case '\b': out[o++] = '\\'; out[o++] = 'b'; break;
            case '\f': out[o++] = '\\'; out[o++] = 'f'; break;
            default:
                if (c < 0x20) {
                    o += (size_t)snprintf(out + o, 8, "\\u%04x", c);
                } else {
                    out[o++] = (char)c;   /* UTF-8 passes through */
                }
                break;
        }
    }
    out[o] = 0;
    return out;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

char* mz_url_decode(const char* s, int plus_as_space) {
    if (!s) return strdup("");
    size_t len = strlen(s);
    char* out = static_cast<char*>(malloc(len + 1));
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '%' && i + 2 < len && hex_val(s[i + 1]) >= 0 && hex_val(s[i + 2]) >= 0) {
            out[o++] = (char)((hex_val(s[i + 1]) << 4) | hex_val(s[i + 2]));
            i += 2;
        } else if (s[i] == '+' && plus_as_space) {
            out[o++] = ' ';
        } else {
            out[o++] = s[i];
        }
    }
    out[o] = 0;
    return out;
}

char* mz_url_encode(const char* s) {
    if (!s) return strdup("");
    size_t cap = strlen(s) * 3 + 4;
    char* out = static_cast<char*>(malloc(cap));
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        unsigned char c = *p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            o += (size_t)snprintf(out + o, 4, "%%%02X", c);
        }
    }
    out[o] = 0;
    return out;
}

/* ================= runtime lock ================= */

/* Owner-thread recursive lock. The interpreter is single-threaded; all
 * Mozhi evaluation (built-in web workers, MZX ABI v2 callbacks) must
 * hold this lock. Recursion is required for the MZX ABI v2 call chain
 * callback -> module export -> nested callback on the SAME thread, and
 * it removes a latent deadlock in the built-in web module where a
 * handler could call back into the module. Ownership is tracked with a
 * TID + depth counter guarded by a plain mutex; PTHREAD_RECURSIVE
 * mutexes are avoided because their initializer is not portable. */
static pthread_mutex_t g_runtime_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_runtime_owner_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_runtime_owner;
static int g_runtime_depth = 0;

static int pthread_same(pthread_t a, pthread_t b) {
#if defined(__linux__)
    return pthread_equal(a, b);
#else
    return pthread_equal(a, b) != 0;
#endif
}

void mz_runtime_lock(void) {
    pthread_t self = pthread_self();
    pthread_mutex_lock(&g_runtime_owner_lock);
    if (g_runtime_depth > 0 && pthread_same(g_runtime_owner, self)) {
        g_runtime_depth++;
        pthread_mutex_unlock(&g_runtime_owner_lock);
        return;
    }
    pthread_mutex_unlock(&g_runtime_owner_lock);
    pthread_mutex_lock(&g_runtime_lock);
    pthread_mutex_lock(&g_runtime_owner_lock);
    g_runtime_owner = self;
    g_runtime_depth = 1;
    pthread_mutex_unlock(&g_runtime_owner_lock);
}

void mz_runtime_unlock(void) {
    pthread_t self = pthread_self();
    pthread_mutex_lock(&g_runtime_owner_lock);
    if (g_runtime_depth == 0 || !pthread_same(g_runtime_owner, self)) {
        /* unbalanced unlock: ignore rather than corrupt state */
        pthread_mutex_unlock(&g_runtime_owner_lock);
        return;
    }
    if (--g_runtime_depth == 0) {
        pthread_mutex_unlock(&g_runtime_owner_lock);
        pthread_mutex_unlock(&g_runtime_lock);
        return;
    }
    pthread_mutex_unlock(&g_runtime_owner_lock);
}

/* dev-reload handshake */
static volatile int g_reload_requested = 0;
void mz_http_request_reload(void)  { g_reload_requested = 1; }
int  mz_http_reload_requested(void){ return g_reload_requested; }
void mz_http_clear_reload(void)    { g_reload_requested = 0; }

/* ================= module registry ================= */

/* Each module file exposes one factory returning a finished OBJ_MODULE. */
Object* mz_math_module(void);
Object* mz_json_module(void);
Object* mz_fs_module(void);
Object* mz_template_module(void);
Object* mz_web_module(void);
Object* mz_http_module(void);
Object* mz_db_module(void);
Object* mz_hash_module(void);

int native_module_exists(const char* name) {
    if (!name) return 0;
    return strcmp(name, "math") == 0 || strcmp(name, "json") == 0 ||
           strcmp(name, "fs") == 0 || strcmp(name, "web") == 0 ||
           strcmp(name, "http") == 0 || strcmp(name, "db") == 0 ||
           strcmp(name, "template") == 0 || strcmp(name, "hash") == 0;
}

Object* native_module_create(const char* name) {
    if (strcmp(name, "math") == 0)     return mz_math_module();
    if (strcmp(name, "json") == 0)     return mz_json_module();
    if (strcmp(name, "fs") == 0)       return mz_fs_module();
    if (strcmp(name, "template") == 0) return mz_template_module();
    if (strcmp(name, "web") == 0)      return mz_web_module();
    if (strcmp(name, "http") == 0)     return mz_http_module();
    if (strcmp(name, "db") == 0)       return mz_db_module();
    if (strcmp(name, "hash") == 0)     return mz_hash_module();
    return mz_errorf("Unknown native module '%s'", name);
}
