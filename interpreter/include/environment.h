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
} Environment;

Environment* env_new(Environment* outer);
void env_free(Environment* env);
int env_set(Environment* env, const char* name, Object* value);
Object* env_get(Environment* env, const char* name);
int env_update(Environment* env, const char* name, Object* value);

#endif
