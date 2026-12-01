/*
 * mz_modules.h — internal shared header for Mozhi native modules
 * (math, json, web, http, fs, db, template).
 *
 * Native modules are registered by modules/mz_native.cpp and bound into the
 * Mozhi environment by `import <name>`. Module members are OBJ_BUILTIN
 * objects created with object_builtin_new_fn() so dispatch goes directly
 * through the function pointer.
 *
 * Conventions:
 *  - Builtin fns receive an OBJ_ARRAY of evaluated arguments (args[0] is the
 *    native object itself for OBJ_NATIVE dispatch) and return a newly owned
 *    Object (never NULL — use object_error_new on failure).
 *  - Reference types (array/map/native/module) passed as arguments are SHARED
 *    with the caller — clones must be made with object_clone() when storing.
 *  - Native payloads live for the process lifetime (or until an explicit
 *    .close()); object_free() does not destroy them.
 */
#ifndef MZ_MODULES_H
#define MZ_MODULES_H

#ifdef __cplusplus
extern "C" {
#endif

#include "object.h"
#include "interpreter.h"
#include <stddef.h>

/* ---------- argument helpers (modules/mz_native.cpp) ---------- */
Object* mz_arg_error(const char* fn, const char* msg);
/* Returns NULL (and does not set anything) when the argument is missing. */
const char* mz_arg_string(Object* args, int i);          /* NULL if not string */
double mz_arg_number(Object* args, int i, int* ok);      /* int or float */
long long mz_arg_int(Object* args, int i, int* ok);
Object* mz_arg_map(Object* args, int i);                 /* NULL if not map */
Object* mz_arg_array(Object* args, int i);               /* NULL if not array */
int mz_argc(Object* args);

/* Convert a map value to C string (caller frees). Returns NULL if missing. */
char* mz_map_get_string(Object* map, const char* key);
long long mz_map_get_int(Object* map, const char* key, long long fallback);

/* ---------- text helpers (modules/mz_native.cpp) ---------- */
/* HTML-escape: & < > " '. Returns malloc'd string. */
char* mz_html_escape(const char* s);
/* JSON-escape a string body (without quotes). Returns malloc'd string. */
char* mz_json_escape(const char* s);
/* Percent-decode (plus becomes space when plus_as_space). malloc'd. */
char* mz_url_decode(const char* s, int plus_as_space);
/* Percent-encode for URL components/query. malloc'd. */
char* mz_url_encode(const char* s);
/* Allocate formatted error object (printf-style). */
Object* mz_errorf(const char* fmt, ...);

/* ---------- JSON (modules/mz_json.cpp) ---------- */
/* Parse JSON text into Mozhi objects. Returns newly owned Object or
 * OBJ_ERROR with position info. Depth-limited. */
Object* mz_json_parse(const char* text);
/* Serialize any Mozhi object to compact JSON. Returns malloc'd string or
 * NULL with err message written into errbuf. */
char* mz_json_stringify(Object* obj, char* errbuf, size_t errlen);
/* Pretty variant; indent spaces (2..16). */
char* mz_json_stringify_pretty(Object* obj, int indent, char* errbuf, size_t errlen);

/* ---------- filesystem (modules/mz_fs.cpp) ---------- */
/* Resolve a user path against the sandbox root. Returns malloc'd absolute
 * path or NULL (writes reason into errbuf). Rejects traversal and paths
 * escaping the sandbox (symlink-aware via realpath when the target exists). */
char* mz_fs_resolve(const char* user_path, char* errbuf, size_t errlen);
/* Sandbox root (canonical, no trailing slash). Pointer to static storage. */
const char* mz_fs_root(void);
/* Override sandbox root (used by fs.set_root and CLI/project config). */
void mz_fs_set_root(const char* root);

/* ---------- template engine (modules/mz_template.cpp) ---------- */
/* Render template file (relative to views root) with a context map.
 * Returns malloc'd HTML or NULL (errbuf gets the reason). */
char* mz_template_render_file(const char* views_root, const char* relpath,
                              Object* data, char* errbuf, size_t errlen);
/* Render template source directly. */
char* mz_template_render_string(const char* source, Object* data,
                                char* errbuf, size_t errlen);
void mz_template_set_strict(int strict);

/* ---------- database (modules/mz_db.cpp) ---------- */
/* Create the `db` native module object. */
Object* mz_db_module(void);

/* ---------- hash (modules/mz_hash.cpp) ----------
 * Digests/HMAC/HKDF over the vendored RFC 6234 reference implementation
 * (vendor/sha-rfc6234). No crypto is implemented in-tree. */
Object* mz_hash_module(void);

/* ---------- web server (modules/mz_http.cpp) ---------- */
Object* mz_web_module(void);      /* `web` module: create() etc. */
Object* mz_http_module(void);     /* `http` client module: get/post/request */

/* Global runtime lock: the interpreter is single-threaded; HTTP worker
 * threads must hold this lock while evaluating Mozhi code. */
void mz_runtime_lock(void);
void mz_runtime_unlock(void);

/* Watchdog support for `mozhi dev` auto-reload: the CLI registers a callback
 * invoked when a request-triggered reload is requested. */
void mz_http_request_reload(void);
int  mz_http_reload_requested(void);
void mz_http_clear_reload(void);

#ifdef __cplusplus
}
#endif

#endif /* MZ_MODULES_H */
