#define _POSIX_C_SOURCE 200809L
#include "environment.h"
#include <string.h>

Environment* env_new(Environment* outer) {
    Environment* env = malloc(sizeof(Environment));
    env->entries = NULL;
    env->outer = outer;
    return env;
}

void env_free(Environment* env) {
    EnvEntry* entry = env->entries;
    while (entry) {
        EnvEntry* next = entry->next;
        free(entry->name);
        object_free(entry->value);
        free(entry);
        entry = next;
    }
    free(env);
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
