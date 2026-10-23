#ifndef ENVIRONMENT_H
#define ENVIRONMENT_H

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
} Environment;

Environment* env_new(Environment* outer);
void env_free(Environment* env);
void env_set_loop_frame(Environment* env);
int env_set(Environment* env, const char* name, Object* value);
Object* env_get(Environment* env, const char* name);
int env_update(Environment* env, const char* name, Object* value);
/* Assign in the CURRENT frame: update if present here, else create a local
 * here (do not leak writes up to enclosing/function-caller scopes). */
int env_assign(Environment* env, const char* name, Object* value);
/* Look up a variable in the current frame only (no scope walk). */
Object* env_get_local(Environment* env, const char* name);

#endif
