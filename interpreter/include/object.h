#ifndef OBJECT_H
#define OBJECT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "ast.h"
#include <stdlib.h>
#include <string.h>

struct Interpreter;

/* Builtins take an OBJ_ARRAY of arguments and return a newly owned Object. */
typedef struct Object Object;
typedef Object* (*BuiltinFn)(Object* args);

/* Native object system: OBJ_NATIVE values carry a payload plus a method
 * table. Method calls (obj.method(args)) resolve the method by name and
 * invoke fn with args[0] = the native object itself. */
typedef struct NativeMethod {
    const char* name;
    Object* (*fn)(Object* args);   /* args[0] = self (native object) */
} NativeMethod;

typedef struct NativeDef {
    const char* kind;                 /* "server", "request", "response", ... */
    const NativeMethod* methods;
    int method_count;
    void (*destroy)(void* payload);   /* explicit-close only; not called by object_free */
} NativeDef;

typedef enum {
    OBJ_NULL,
    OBJ_INT,
    OBJ_FLOAT,
    OBJ_STRING,
    OBJ_BOOLEAN,
    OBJ_ARRAY,
    OBJ_MAP,
    OBJ_FUNCTION,
    OBJ_BUILTIN,
    OBJ_RETURN,
    OBJ_ERROR,
    OBJ_BREAK,
    OBJ_CONTINUE,
    OBJ_CLASS,
    OBJ_INSTANCE,
    OBJ_MODULE,
    OBJ_NATIVE,
} ObjectType;

struct Object {
    ObjectType type;
    union {
        long long int_val;   /* 64-bit signed integers (v3.5) */
        double float_val;
        char* string_val;
        int bool_val;
        struct { struct Object** elements; int count; } array;
        struct {
            char** keys;             /* insertion-ordered keys */
            struct Object** values;  /* parallel values */
            int count;
            int capacity;
        } map;
        struct {
            FunctionLiteral* def;
            struct Environment* env;
        } function;
        struct {
            char* name;
            BuiltinFn fn;            /* direct dispatch (NULL -> builtins[] lookup) */
        } builtin;
        struct { struct Object* value; } return_val;
        struct { char* message; } error;
        struct {
            char* name;
            struct Object** methods;
            int method_count;
        } class_data;
        struct {
            char* class_name;
            struct Object** fields;
            int field_count;
            struct Object** methods;
            int method_count;
        } instance;
        struct {
            char* name;
            struct Environment* env;
        } module;
        struct {
            const NativeDef* def;    /* dispatch table + destructor */
            void* payload;           /* native handle (socket, sqlite3*, FILE*, ...) */
        } native;
    } as;
    int ref_count;
};

Object* object_new(ObjectType type);
Object* object_int_new(long long value);
Object* object_float_new(double value);
Object* object_string_new(const char* value);
Object* object_boolean_new(int value);
Object* object_null_new(void);
Object* object_array_new(int count);
Object* object_function_new(FunctionLiteral* def, struct Environment* env);
Object* object_builtin_new(const char* name);
Object* object_builtin_new_fn(const char* name, BuiltinFn fn);
/* Store the script's own argv words (after the script path) for args(). */
void object_set_script_args(int argc, char** argv);
Object* object_return_new(Object* value);
Object* object_error_new(const char* message);
Object* object_module_new(const char* name, struct Environment* env);
Object* object_map_new(void);
Object* object_native_new(const NativeDef* def, void* payload);
void object_free(Object* obj);
Object* object_clone(Object* obj);
const char* object_type_name(ObjectType type);

/* Map operations (keys are strings; insertion order preserved) */
int map_set(Object* map, const char* key, Object* value);      /* takes ownership of value */
Object* map_get(Object* map, const char* key);                 /* borrowed pointer, NULL if missing */
int map_has(Object* map, const char* key);
int map_delete(Object* map, const char* key);

/* Render any Object as a human-readable Mozhi literal (recursive, maps/arrays).
 * Returns malloc'd string. */
char* object_to_display_string(Object* obj);

/* Call a Mozhi function object with the given arguments (evaluates in the
 * interpreter). Used by native modules to invoke Mozhi callbacks.
 * Returns a newly owned Object (never NULL; OBJ_ERROR on failure). */
Object* interpreter_call_function(struct Interpreter* interp, Object* fn,
                                  Object** args, int argc);

/* Native module registry: `import <name>` for these names binds a native
 * module object instead of searching for a .mz file. Implemented in
 * modules/mz_native.cpp */
int native_module_exists(const char* name);
Object* native_module_create(const char* name);   /* OBJ_MODULE with native members */

/* Global builtin function table (object.cpp) */
typedef struct {
    const char* name;
    BuiltinFn fn;
} Builtin;

extern Builtin builtins[];
extern int builtin_count;

#ifdef __cplusplus
}
#endif

#endif
