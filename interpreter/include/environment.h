#ifndef ENVIRONMENT_H
#define ENVIRONMENT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "object.h"
#include <stdlib.h>

typedef struct EnvEntry {
    char* name;
    Object* value;
    struct EnvEntry* next;
} EnvEntry;

typedef struct Environment {
    EnvEntry* entries;
    struct Environment* outer;
    int loop_frame;   /* loop bodies assign through to enclosing scopes */
    int refs;         /* reference count: closures retain their captured env */
} Environment;

Environment* env_new(Environment* outer);
void env_free(Environment* env);
/* Closure capture support: a captured environment is kept alive until the
 * last holder (function object) releases it. env_free is an alias of
 * env_release so existing call sites stay valid. */
void env_retain(Environment* env);
void env_release(Environment* env);
void env_set_loop_frame(Environment* env);
int env_set(Environment* env, const char* name, Object* value);
Object* env_get(Environment* env, const char* name);
int env_update(Environment* env, const char* name, Object* value);
/* Assign in the CURRENT frame: update if present here, else create a local
 * here (do not leak writes up to enclosing/function-caller scopes). */
int env_assign(Environment* env, const char* name, Object* value);
/* Look up a variable in the current frame only (no scope walk). */
Object* env_get_local(Environment* env, const char* name);
/* Unbind and return the entry holding value v (identity) from the current
 * frame, transferring ownership to the caller. NULL when not a binding. */
Object* env_take_local(Environment* env, Object* v);

#ifdef __cplusplus
}
#endif

#endif
