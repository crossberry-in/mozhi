#define _POSIX_C_SOURCE 200809L
#include "environment.h"
#include <string.h>
#include <stdint.h>

/* ---- Name interning (v3.5 performance) ----
 * Function calls strdup the same parameter names on every invocation.
 * Interning keeps ONE canonical copy of each distinct name for the whole
 * process; env entries just point at it, so env_free no longer frees
 * names. The intern table is bounded by the number of distinct
 * identifiers in the program.
 *
 * v3.13 performance: identifier TOKEN literals are interned too (see
 * token.cpp), so both sides of every env lookup usually hold the SAME
 * canonical pointer. All scope walks below therefore test pointer
 * equality first and only fall back to strcmp for non-interned names
 * (runtime-generated names, host-embedded API users). */
typedef struct Interned {
    char* str;
    struct Interned* next;
} Interned;

#define INTERN_BUCKETS 1024
static Interned* g_intern_buckets[INTERN_BUCKETS] = {0};

static unsigned intern_hash(const char* name) {
    unsigned h = 2166136261u;   /* FNV-1a */
    for (const char* p = name; *p; p++) {
        h ^= (unsigned char)*p;
        h *= 16777619u;
    }
    return h & (INTERN_BUCKETS - 1);
}

const char* mz_intern(const char* name) {
    unsigned h = intern_hash(name);
    for (Interned* i = g_intern_buckets[h]; i; i = i->next) {
        if (i->str == name || strcmp(i->str, name) == 0) return i->str;
    }
    Interned* i = static_cast<Interned*>(malloc(sizeof(Interned)));
    i->str = strdup(name);
    i->next = g_intern_buckets[h];
    g_intern_buckets[h] = i;
    return i->str;
}

static const char* env_intern(const char* name) {
    return mz_intern(name);
}

#define ENV_INDEX_BUCKETS 32u
static unsigned env_index_bucket(const char* name) {
    uintptr_t x = (uintptr_t)name;
    x ^= x >> 17;
    x *= (uintptr_t)0xed5ad4bbU;
    x ^= x >> 11;
    return (unsigned)x & (ENV_INDEX_BUCKETS - 1u);
}

static EnvEntry* env_find(Environment* env, const char* name) {
    if (!env || !name) return NULL;
    unsigned bucket = env_index_bucket(name);
    for (EnvEntry* e = env->index[bucket]; e; e = e->hash_next) {
        if (e->name == name) return e;
    }
    /* Preserve callers that pass equal, non-interned C strings. */
    for (EnvEntry* e = env->entries; e; e = e->next) {
        if (e->name != name && strcmp(e->name, name) == 0) return e;
    }
    return NULL;
}

static void env_index_add(Environment* env, EnvEntry* entry) {
    unsigned bucket = env_index_bucket(entry->name);
    entry->hash_next = env->index[bucket];
    env->index[bucket] = entry;
}

static void env_index_remove(Environment* env, EnvEntry* entry) {
    unsigned bucket = env_index_bucket(entry->name);
    EnvEntry** link = &env->index[bucket];
    while (*link && *link != entry) link = &(*link)->hash_next;
    if (*link) *link = entry->hash_next;
    entry->hash_next = NULL;
}

/* ---- Environment/entry shell pools (same rationale as the object pool
 * in object.cpp: per-thread free lists, no locking) ---- */
static thread_local Environment* g_env_pool = NULL;
static thread_local int g_env_pool_len = 0;
static thread_local EnvEntry* g_entry_pool = NULL;
static thread_local int g_entry_pool_len = 0;
#define ENV_POOL_MAX 4096

/* Pooled entry allocation with interned name (names are never freed). */
static EnvEntry* env_alloc_entry(const char* name, Object* value, EnvEntry* next) {
    EnvEntry* entry;
    if (g_entry_pool) {
        entry = g_entry_pool;
        g_entry_pool = entry->next;
        g_entry_pool_len--;
    } else {
        entry = static_cast<EnvEntry*>(malloc(sizeof(EnvEntry)));
    }
    entry->name = (char*)env_intern(name);
    entry->value = value;
    entry->hash_next = NULL;
    entry->next = next;
    return entry;
}


Environment* env_new(Environment* outer) {
    Environment* env;
    if (g_env_pool) {
        env = g_env_pool;
        g_env_pool = env->outer;          /* freelist next pointer */
        g_env_pool_len--;
    } else {
        env = static_cast<Environment*>(malloc(sizeof(Environment)));
    }
    env->entries = NULL;
    memset(env->index, 0, sizeof(env->index));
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
        object_free(entry->value);
        /* entry->name is interned (process-lifetime) — never freed here. */
        if (g_entry_pool_len < ENV_POOL_MAX) {
            entry->next = g_entry_pool;
            g_entry_pool = entry;
            g_entry_pool_len++;
        } else {
            free(entry);
        }
        entry = next;
    }
    memset(env->index, 0, sizeof(env->index));
    Environment* outer = env->outer;
    if (g_env_pool_len < ENV_POOL_MAX) {
        env->outer = g_env_pool;          /* freelist next pointer */
        g_env_pool = env;
        g_env_pool_len++;
    } else {
        free(env);
    }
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
            env_index_remove(env, e);
            /* e->name is interned — never freed; recycle the shell. */
            if (g_entry_pool_len < ENV_POOL_MAX) {
                e->next = g_entry_pool;
                g_entry_pool = e;
                g_entry_pool_len++;
            } else {
                free(e);
            }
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
        if (entry->name == name || strcmp(entry->name, name) == 0) {
            object_free(entry->value);
            entry->value = value;
            return 1;
        }
        entry = entry->next;
    }
    entry = env_alloc_entry(name, value, env->entries);
    env->entries = entry;
    return 1;
}

Object* env_get(Environment* env, const char* name) {
    EnvEntry* entry = env->entries;
    while (entry) {
        if (entry->name == name || strcmp(entry->name, name) == 0) {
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
        if (entry->name == name || strcmp(entry->name, name) == 0) {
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
        if (entry->name == name || strcmp(entry->name, name) == 0) {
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
                if (o->name == name || strcmp(o->name, name) == 0) {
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
    entry = env_alloc_entry(name, value, env->entries);
    env->entries = entry;
    return 1;
}

int env_update(Environment* env, const char* name, Object* value) {
    EnvEntry* entry = env->entries;
    while (entry) {
        if (entry->name == name || strcmp(entry->name, name) == 0) {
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
