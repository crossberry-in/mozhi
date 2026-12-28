/*
 * mz_fs.cpp — native `fs` module with a path sandbox.
 *
 * import fs
 * fs.read(path)             -> string
 * fs.write(path, content)   -> null (0644, no dir creation)
 * fs.append(path, content)  -> null
 * fs.read_bytes(path)       -> array of int 0..255 (byte-exact; NUL-safe)
 * fs.write_bytes(path, b)   -> null (b = array of int 0..255)
 * fs.exists(path)           -> boolean
 * fs.list(path)             -> array of maps: { name, type, size }
 * fs.mkdir(path)            -> null (creates parents, like mkdir -p)
 * fs.remove(path)           -> boolean (files only by default)
 * fs.remove(path, true)     -> recursive directory removal (explicit opt-in)
 * fs.stat(path)             -> map { name, type, size, modified }
 * fs.set_root(path)         -> change sandbox root (defaults to cwd)
 * fs.get_root()             -> sandbox root string
 *
 * Security rules:
 *  - Every path is resolved against the sandbox root (cwd at startup).
 *  - ".." components are rejected outright; symlink targets are verified
 *    with realpath() so links cannot escape the sandbox.
 *  - fs.remove is non-recursive by default; recursive removal requires an
 *    explicit second argument and never follows symlinks (uses unlink/rmdir).
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "mz_modules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <time.h>

static char g_fs_root[PATH_MAX] = {0};

static void canonicalize_root(void) {
    if (g_fs_root[0]) return;
    char buf[PATH_MAX];
    if (getcwd(buf, sizeof(buf))) {
        realpath(buf, g_fs_root);
    } else {
        strcpy(g_fs_root, "/");
    }
    /* strip trailing slash except root */
    size_t n = strlen(g_fs_root);
    while (n > 1 && g_fs_root[n - 1] == '/') g_fs_root[--n] = 0;
}

const char* mz_fs_root(void) {
    canonicalize_root();
    return g_fs_root;
}

void mz_fs_set_root(const char* root) {
    if (!root || !root[0]) return;
    char resolved[PATH_MAX];
    if (realpath(root, resolved)) {
        size_t n = strlen(resolved);
        while (n > 1 && resolved[n - 1] == '/') resolved[--n] = 0;
        strncpy(g_fs_root, resolved, sizeof(g_fs_root) - 1);
    }
}

static int path_has_dotdot(const char* p) {
    /* reject any ".." path component */
    const char* q = p;
    while ((q = strstr(q, "..")) != NULL) {
        int start_ok = (q == p || q[-1] == '/');
        int end_ok = (q[2] == 0 || q[2] == '/');
        if (start_ok && end_ok) return 1;
        q += 2;
    }
    return 0;
}

char* mz_fs_resolve(const char* user_path, char* errbuf, size_t errlen) {
    canonicalize_root();
    errbuf[0] = 0;
    if (!user_path || !user_path[0]) {
        snprintf(errbuf, errlen, "fs: path must be a non-empty string");
        return NULL;
    }
    if (path_has_dotdot(user_path)) {
        snprintf(errbuf, errlen, "fs: path traversal rejected ('..' is not allowed in '%s')", user_path);
        return NULL;
    }
    /* Build absolute candidate: absolute paths must already be inside root */
    char candidate[PATH_MAX];
    if (user_path[0] == '/') {
        snprintf(candidate, sizeof(candidate), "%s", user_path);
    } else {
        snprintf(candidate, sizeof(candidate), "%s/%s", g_fs_root, user_path);
    }
    /* collapse ./ and duplicate slashes */
    char clean[PATH_MAX];
    size_t o = 0;
    for (size_t i = 0; i < strlen(candidate) && o < sizeof(clean) - 1; i++) {
        if (candidate[i] == '/' && o > 0 && clean[o - 1] == '/') continue;
        clean[o++] = candidate[i];
    }
    clean[o] = 0;

    /* If the target (or any prefix) is a symlink, realpath and verify prefix */
    char resolved[PATH_MAX];
    if (realpath(clean, resolved)) {
        size_t rl = strlen(resolved);
        size_t fl = strlen(g_fs_root);
        if (rl < fl || (strncmp(resolved, g_fs_root, fl) != 0) ||
            (rl > fl && resolved[fl] != '/')) {
            snprintf(errbuf, errlen, "fs: path escapes sandbox root: %s", user_path);
            return NULL;
        }
        return strdup(resolved);
    }
    /*
     * Target may not exist yet (e.g. fs.mkdir("new/a/b")). Walk upward
     * until an existing ancestor is found and canonicalize it. Checking
     * only the immediate parent is unsafe: if that parent does not exist,
     * an earlier symlink in the path could escape the sandbox.
     */
    char parent[PATH_MAX];
    if (strlen(clean) >= sizeof(parent)) {
        snprintf(errbuf, errlen, "fs: path is too long");
        return NULL;
    }
    strcpy(parent, clean);
    for (;;) {
        char presolved[PATH_MAX];
        if (realpath(parent, presolved)) {
            size_t pl = strlen(presolved);
            size_t fl = strlen(g_fs_root);
            if (pl < fl || strncmp(presolved, g_fs_root, fl) != 0 ||
                (pl > fl && presolved[fl] != '/')) {
                snprintf(errbuf, errlen, "fs: path escapes sandbox root: %s", user_path);
                return NULL;
            }
            break;
        }
        char* last_slash = strrchr(parent, '/');
        if (!last_slash) {
            snprintf(errbuf, errlen, "fs: cannot resolve parent for '%s'", user_path);
            return NULL;
        }
        if (last_slash == parent) {
            parent[1] = 0; /* reached filesystem root */
            if (strcmp(parent, "/") == 0) {
                char presolved_root[PATH_MAX];
                if (!realpath(parent, presolved_root)) {
                    snprintf(errbuf, errlen, "fs: cannot resolve parent for '%s'", user_path);
                    return NULL;
                }
                size_t pl = strlen(presolved_root);
                size_t fl = strlen(g_fs_root);
                if (pl < fl || strncmp(presolved_root, g_fs_root, fl) != 0 ||
                    (pl > fl && presolved_root[fl] != '/')) {
                    snprintf(errbuf, errlen, "fs: path escapes sandbox root: %s", user_path);
                    return NULL;
                }
                break;
            }
        } else {
            *last_slash = 0;
        }
    }
    return strdup(clean);
}

/* ---------- module functions ---------- */

static Object* fs_read(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.read(path): path must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    FILE* f = fopen(abs, "rb");
    if (!f) {
        Object* e = mz_errorf("fs.read: cannot open '%s': %s", path, strerror(errno));
        free(abs);
        return e;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = static_cast<char*>(malloc((size_t)size + 1));
    size_t rd = fread(buf, 1, (size_t)size, f);
    buf[rd] = 0;
    fclose(f);
    Object* out = object_string_new(buf);
    free(buf);
    free(abs);
    return out;
}

static Object* fs_write(Object* args) {
    const char* path = mz_arg_string(args, 0);
    const char* content = mz_arg_string(args, 1);
    if (!path) return mz_errorf("fs.write(path, content): path must be a string");
    if (!content) return mz_errorf("fs.write(path, content): content must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    FILE* f = fopen(abs, "wb");
    if (!f) {
        Object* e = mz_errorf("fs.write: cannot open '%s' for writing: %s", path, strerror(errno));
        free(abs);
        return e;
    }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    free(abs);
    return object_null_new();
}

static Object* fs_append(Object* args) {
    const char* path = mz_arg_string(args, 0);
    const char* content = mz_arg_string(args, 1);
    if (!path) return mz_errorf("fs.append(path, content): path must be a string");
    if (!content) return mz_errorf("fs.append(path, content): content must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    FILE* f = fopen(abs, "ab");
    if (!f) {
        Object* e = mz_errorf("fs.append: cannot open '%s': %s", path, strerror(errno));
        free(abs);
        return e;
    }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    free(abs);
    return object_null_new();
}

/* fs.read_bytes(path) → array of int 0..255 (byte-exact file read).
 *
 * read_file/append/write are string-based and C-string terminated, so a
 * binary artifact (MZX container, ELF object) cannot round-trip through
 * them: every NUL byte truncates. read_bytes/write_bytes are the byte
 * counterpart of the existing text pair, returning/taking arrays of byte
 * ints — the same value shape the `hash` module already uses for digest
 * inputs/outputs — under the same path sandbox as every other fs call.
 * (Stage 5 substrate extension: see docs/tera/STAGE5_SOURCE_AUDIT.md §4.1.) */
static Object* fs_read_bytes(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.read_bytes(path): path must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    FILE* f = fopen(abs, "rb");
    if (!f) {
        Object* e = mz_errorf("fs.read_bytes: cannot open '%s': %s", path, strerror(errno));
        free(abs);
        return e;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size < 0) {
        fclose(f);
        free(abs);
        return mz_errorf("fs.read_bytes: cannot stat '%s'", path);
    }
    fseek(f, 0, SEEK_SET);
    Object* out = object_array_new((size_t)size);
    unsigned char* buf = static_cast<unsigned char*>(malloc((size_t)size ? (size_t)size : 1));
    if (!buf) {
        fclose(f);
        free(abs);
        return mz_errorf("fs.read_bytes: out of memory");
    }
    size_t rd = size ? fread(buf, 1, (size_t)size, f) : 0;
    fclose(f);
    if (rd != (size_t)size) {
        free(buf);
        free(abs);
        return mz_errorf("fs.read_bytes: short read on '%s'", path);
    }
    for (long i = 0; i < size; i++) {
        out->as.array.elements[i] = object_int_new((int)buf[i]);
    }
    free(buf);
    free(abs);
    return out;
}

/* fs.write_bytes(path, bytes) → null (bytes = array of int 0..255). */
static Object* fs_write_bytes(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.write_bytes(path, bytes): path must be a string");
    Object* arr = args && args->as.array.count >= 2 ? args->as.array.elements[1] : NULL;
    if (!arr || arr->type != OBJ_ARRAY) {
        return mz_errorf("fs.write_bytes(path, bytes): bytes must be an array of int 0..255");
    }
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    size_t n = arr->as.array.count;
    unsigned char* buf = static_cast<unsigned char*>(malloc(n ? n : 1));
    if (!buf) {
        free(abs);
        return mz_errorf("fs.write_bytes: out of memory");
    }
    for (size_t i = 0; i < n; i++) {
        Object* el = arr->as.array.elements[i];
        if (!el || el->type != OBJ_INT || el->as.int_val < 0 || el->as.int_val > 255) {
            free(buf);
            free(abs);
            return mz_errorf("fs.write_bytes: byte %zu is not an int in 0..255", i);
        }
        buf[i] = (unsigned char)el->as.int_val;
    }
    FILE* f = fopen(abs, "wb");
    if (!f) {
        Object* e = mz_errorf("fs.write_bytes: cannot open '%s' for writing: %s", path, strerror(errno));
        free(buf);
        free(abs);
        return e;
    }
    if (n) fwrite(buf, 1, n, f);
    fclose(f);
    free(buf);
    free(abs);
    return object_null_new();
}

static Object* fs_exists(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.exists(path): path must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_boolean_new(0);
    struct stat st;
    int ok = stat(abs, &st) == 0;
    free(abs);
    return object_boolean_new(ok);
}

static Object* fs_list(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.list(path): path must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    DIR* d = opendir(abs);
    if (!d) {
        Object* e = mz_errorf("fs.list: cannot open directory '%s': %s", path, strerror(errno));
        free(abs);
        return e;
    }
    Object* arr = object_array_new(0);
    int count = 0;
    struct dirent* entry;
    while ((entry = readdir(d)) != NULL) {
        const char* name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char fullpath[PATH_MAX];
        snprintf(fullpath, sizeof(fullpath), "%s/%s", abs, name);
        struct stat st;
        int is_dir = 0;
        long long size = 0;
        if (lstat(fullpath, &st) == 0) {
            is_dir = S_ISDIR(st.st_mode);
            size = (long long)st.st_size;
        }
        Object* info = object_map_new();
        map_set(info, "name", object_string_new(name));
        map_set(info, "type", object_string_new(is_dir ? "dir" : "file"));
        map_set(info, "size", object_int_new((int)size));
        arr->as.array.elements = static_cast<Object**>(realloc(arr->as.array.elements, sizeof(Object*) * (size_t)(count + 1)));
        arr->as.array.elements[count++] = info;
        arr->as.array.count = count;
    }
    closedir(d);
    free(abs);
    return arr;
}

static int mkdir_p(const char* path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return -1;
    if (tmp[len - 1] == '/') tmp[len - 1] = 0;
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static Object* fs_mkdir(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.mkdir(path): path must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    if (mkdir_p(abs) != 0) {
        Object* e = mz_errorf("fs.mkdir: cannot create '%s': %s", path, strerror(errno));
        free(abs);
        return e;
    }
    free(abs);
    return object_null_new();
}

/* Non-recursive removal: files and empty dirs only. */
static int remove_entry(const char* path) {
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        return rmdir(path);   /* only succeeds when empty */
    }
    return unlink(path);
}

/* Recursive removal with symlink protection: never descends through
 * symlinks (lstat checks each entry; symlinks are unlinked, not followed). */
static int remove_recursive(const char* path) {
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path);
    DIR* d = opendir(path);
    if (!d) return -1;
    struct dirent* entry;
    int rc = 0;
    while ((entry = readdir(d)) != NULL && rc == 0) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        char child[PATH_MAX];
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        rc = remove_recursive(child);
    }
    closedir(d);
    if (rc != 0) return rc;
    return rmdir(path);
}

static Object* fs_remove(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.remove(path[, recursive]): path must be a string");
    int recursive = 0;
    if (mz_argc(args) >= 2) {
        int err = 0;
        recursive = (int)mz_arg_int(args, 1, &err);
    }
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    int rc = recursive ? remove_recursive(abs) : remove_entry(abs);
    free(abs);
    if (rc != 0) {
        if (errno == ENOENT) return object_boolean_new(0);
        return mz_errorf("fs.remove: cannot remove '%s': %s", path, strerror(errno));
    }
    return object_boolean_new(1);
}

static Object* fs_stat(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.stat(path): path must be a string");
    char errbuf[512];
    char* abs = mz_fs_resolve(path, errbuf, sizeof(errbuf));
    if (!abs) return object_error_new(errbuf);
    struct stat st;
    if (stat(abs, &st) != 0) {
        Object* e = mz_errorf("fs.stat: cannot stat '%s': %s", path, strerror(errno));
        free(abs);
        return e;
    }
    Object* info = object_map_new();
    const char* base = strrchr(abs, '/');
    map_set(info, "name", object_string_new(base ? base + 1 : abs));
    map_set(info, "type", object_string_new(S_ISDIR(st.st_mode) ? "dir" : "file"));
    map_set(info, "size", object_int_new((int)st.st_size));
    map_set(info, "modified", object_int_new((int)st.st_mtime));
    free(abs);
    return info;
}

static Object* fs_set_root_fn(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("fs.set_root(path): path must be a string");
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) {
        return mz_errorf("fs.set_root: cannot resolve '%s': %s", path, strerror(errno));
    }
    mz_fs_set_root(resolved);
    return object_null_new();
}

static Object* fs_get_root_fn(Object* args) {
    (void)args;
    return object_string_new(mz_fs_root());
}

Object* mz_fs_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "read", object_builtin_new_fn("read", fs_read));
    env_set(menv, "write", object_builtin_new_fn("write", fs_write));
    env_set(menv, "append", object_builtin_new_fn("append", fs_append));
    env_set(menv, "read_bytes", object_builtin_new_fn("read_bytes", fs_read_bytes));
    env_set(menv, "write_bytes", object_builtin_new_fn("write_bytes", fs_write_bytes));
    env_set(menv, "exists", object_builtin_new_fn("exists", fs_exists));
    env_set(menv, "list", object_builtin_new_fn("list", fs_list));
    env_set(menv, "mkdir", object_builtin_new_fn("mkdir", fs_mkdir));
    env_set(menv, "remove", object_builtin_new_fn("remove", fs_remove));
    env_set(menv, "stat", object_builtin_new_fn("stat", fs_stat));
    env_set(menv, "set_root", object_builtin_new_fn("set_root", fs_set_root_fn));
    env_set(menv, "get_root", object_builtin_new_fn("get_root", fs_get_root_fn));
    return object_module_new("fs", menv);
}
