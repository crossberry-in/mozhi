#define _POSIX_C_SOURCE 200809L
#include "environment.h"
#include <string.h>

Environment* env_new(Environment* outer) {
    Environment* env = malloc(sizeof(Environment));
    env->entries = NULL;
    env->outer = outer;
    env->loop_frame = 0;
    env->refs = 1;
    if (outer) env_retain(outer);   /* child holds a reference to its parent */
    return env;
}

void env_retain(Environment* env) {
    if (env) env->refs++;
}

void env_release(Environment* env) {
    if (!env) return;
    if (--env->refs > 0) return;
    EnvEntry* entry = env->entries;
    while (entry) {
        EnvEntry* next = entry->next;
        free(entry->name);
        object_free(entry->value);
        free(entry);
        entry = next;
    }
    Environment* outer = env->outer;
    free(env);
    env_release(outer);
}

void env_free(Environment* env) {
    env_release(env);
}

/* Remove and return the entry bound to value `v` in the CURRENT frame
 * (identity comparison), transferring ownership of v to the caller.
 * Returns NULL when v is not a direct binding of this frame. Used by the
 * return path so that `return <local map/array>` hands over the object
 * itself (reference semantics) instead of a deep clone. */
Object* env_take_local(Environment* env, Object* v) {
    if (!env || !v) return NULL;
    EnvEntry** link = &env->entries;
    while (*link) {
        EnvEntry* e = *link;
        if (e->value == v) {
            *link = e->next;
            free(e->name);
            free(e);
            return v;
        }
        link = &e->next;
    }
    return NULL;
}

void env_set_loop_frame(Environment* env) {
    if (env) env->loop_frame = 1;
}

int env_set(Environment* env, const char* name, Object* value) {
    EnvEntry* entry = env->entries;
    while (entry) {
        if (strcmp(entry->name, name) == 0) {
            object_free(entry->value);
            entry->value = value;
            return 1;
        }
        entry = entry->next;
    }
    entry = malloc(sizeof(EnvEntry));
    entry->name = strdup(name);
    entry->value = value;
    entry->next = env->entries;
    env->entries = entry;
    return 1;
}

Object* env_get(Environment* env, const char* name) {
    EnvEntry* entry = env->entries;
    while (entry) {
        if (strcmp(entry->name, name) == 0) {
            return entry->value;
        }
        entry = entry->next;
    }
    if (env->outer) {
        return env_get(env->outer, name);
    }
    return NULL;
}

Object* env_get_local(Environment* env, const char* name) {
    EnvEntry* entry = env->entries;
    while (entry) {
        if (strcmp(entry->name, name) == 0) {
            return entry->value;
        }
        entry = entry->next;
    }
    return NULL;
}

int env_assign(Environment* env, const char* name, Object* value) {
    /* Update in the current frame if it already exists here. */
    EnvEntry* entry = env->entries;
    while (entry) {
        if (strcmp(entry->name, name) == 0) {
            object_free(entry->value);
            entry->value = value;
            return 1;
        }
        entry = entry->next;
    }
    /* Loop frames (for / for-in bodies) assign through to enclosing scopes
     * so accumulator patterns like `total = total + n` work as expected. */
    if (env->loop_frame) {
        Environment* outer = env->outer;
        while (outer) {
            EnvEntry* o = outer->entries;
            while (o) {
                if (strcmp(o->name, name) == 0) {
                    object_free(o->value);
                    o->value = value;
                    return 1;
                }
                o = o->next;
            }
            if (!outer->loop_frame) break;   /* stop at function boundary */
            outer = outer->outer;
        }
    }
    /* Otherwise create a NEW local in the current frame. This keeps function
     * locals isolated from the caller's scope (a function's `i = 0` must not
     * overwrite the caller's `i`), matching the documented scoping rules. */
    entry = malloc(sizeof(EnvEntry));
    entry->name = strdup(name);
    entry->value = value;
    entry->next = env->entries;
    env->entries = entry;
    return 1;
}

int env_update(Environment* env, const char* name, Object* value) {
    EnvEntry* entry = env->entries;
    while (entry) {
        if (strcmp(entry->name, name) == 0) {
            object_free(entry->value);
            entry->value = value;
            return 1;
        }
        entry = entry->next;
    }
    if (env->outer) {
        return env_update(env->outer, name, value);
    }
    return 0;
}
