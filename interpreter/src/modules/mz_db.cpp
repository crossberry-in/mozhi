/*
 * mz_db.cpp — native `db` module (SQLite via libsqlite3).
 *
 * import db
 * let conn = db.connect({ driver: "sqlite", path: "data/app.db" })
 * let rows = conn.query("SELECT id, name FROM users WHERE active = ?", [true])
 * let info = conn.exec("INSERT INTO users(name) VALUES (?)", ["Ada"])
 * info.affected_rows, info.last_insert_id
 * conn.begin() / conn.commit() / conn.rollback()
 * conn.migrate([{ name: "init", sql: "CREATE TABLE ..." }, ...])
 * conn.close()
 *
 * Rules:
 *  - Only the "sqlite" driver exists; unknown drivers are an error.
 *  - Values are ALWAYS bound through prepared statements (never string
 *    interpolation), so SQL injection via user data is not possible.
 *  - Explicit transactions via begin/commit/rollback; migrate() runs each
 *    migration in its own transaction and tracks applied names in the
 *    _mozhi_migrations table.
 *  - Rows are returned as insertion-ordered maps; NULL becomes null,
 *    INTEGER -> int, FLOAT -> float, TEXT -> string, BLOB -> string (raw bytes).
 *  - Resources: the connection stays open for the process lifetime unless
 *    conn.close() is called explicitly.
 */
#define _POSIX_C_SOURCE 200809L
#include "mz_modules.h"

#ifdef MOZHI_NO_DB
/* Build fallback for platforms without libsqlite3 (e.g. some cross-compile
 * targets): `import db` works but connecting always errors. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Object* db_unavailable(Object* args) {
    (void)args;
    return object_error_new("db: SQLite support is not compiled into this build (MOZHI_NO_DB)");
}

Object* mz_db_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "connect", object_builtin_new_fn("connect", db_unavailable));
    return object_module_new("db", menv);
}

#else

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

typedef struct {
    sqlite3* handle;
    char path[1024];
    int closed;
    int in_transaction;
} DbConn;

/* ---------- native plumbing ---------- */

namespace { extern const NativeDef g_db_conn_def; }

static DbConn* db_self(Object* args) {
    if (mz_argc(args) < 1) return NULL;
    Object* self = args->as.array.elements[0];
    if (!self || self->type != OBJ_NATIVE) return NULL;
    if (self->as.native.def != &g_db_conn_def) return NULL;
    return (DbConn*)self->as.native.payload;
}

static void db_conn_destroy(void* payload) {
    DbConn* conn = (DbConn*)payload;
    if (conn && conn->handle && !conn->closed) {
        sqlite3_close_v2(conn->handle);
        conn->handle = NULL;
    }
    free(conn);
}

/* Bind params array (index 0 -> SQL parameter 1). Returns SQLITE_OK or error. */
static int db_bind_params(sqlite3_stmt* stmt, Object* params, char* errbuf, size_t errlen) {
    int nparams = sqlite3_bind_parameter_count(stmt);
    int provided = (params && params->type == OBJ_ARRAY) ? params->as.array.count : 0;
    if (provided != nparams) {
        snprintf(errbuf, errlen, "db: query expects %d parameter(s), got %d", nparams, provided);
        return SQLITE_MISUSE;
    }
    for (int i = 0; i < provided; i++) {
        Object* v = params->as.array.elements[i];
        int rc = SQLITE_OK;
        switch (v->type) {
            case OBJ_NULL:
                rc = sqlite3_bind_null(stmt, i + 1);
                break;
            case OBJ_INT:
                rc = sqlite3_bind_int64(stmt, i + 1, (sqlite3_int64)v->as.int_val);
                break;
            case OBJ_FLOAT:
                rc = sqlite3_bind_double(stmt, i + 1, v->as.float_val);
                break;
            case OBJ_BOOLEAN:
                rc = sqlite3_bind_int(stmt, i + 1, v->as.bool_val ? 1 : 0);
                break;
            case OBJ_STRING:
                rc = sqlite3_bind_text(stmt, i + 1, v->as.string_val, -1, SQLITE_TRANSIENT);
                break;
            default:
                snprintf(errbuf, errlen, "db: cannot bind value of type %s (use null/int/float/string/bool)",
                         object_type_name(v->type));
                return SQLITE_MISUSE;
        }
        if (rc != SQLITE_OK) {
            snprintf(errbuf, errlen, "db: bind failed: %s", sqlite3_errmsg(sqlite3_db_handle(stmt)));
            return rc;
        }
    }
    return SQLITE_OK;
}

/* Convert one row into a map using column names */
static Object* db_row_to_map(sqlite3_stmt* stmt) {
    Object* row = object_map_new();
    int ncols = sqlite3_column_count(stmt);
    for (int i = 0; i < ncols; i++) {
        const char* name = sqlite3_column_name(stmt, i);
        if (!name) name = "column";
        Object* val = NULL;
        switch (sqlite3_column_type(stmt, i)) {
            case SQLITE_INTEGER:
                val = object_int_new((int)sqlite3_column_int64(stmt, i));
                break;
            case SQLITE_FLOAT:
                val = object_float_new(sqlite3_column_double(stmt, i));
                break;
            case SQLITE_TEXT:
                val = object_string_new((const char*)sqlite3_column_text(stmt, i));
                break;
            case SQLITE_BLOB: {
                const void* blob = sqlite3_column_blob(stmt, i);
                int nbytes = sqlite3_column_bytes(stmt, i);
                if (!blob) blob = "";
                char* s = static_cast<char*>(malloc((size_t)nbytes + 1));
                memcpy(s, blob, (size_t)nbytes);
                s[nbytes] = 0;
                val = object_string_new(s);
                free(s);
                break;
            }
            default:
                val = object_null_new();
                break;
        }
        map_set(row, name, val);
    }
    return row;
}

static Object* db_error(DbConn* conn, const char* context) {
    if (conn && conn->handle) {
        return mz_errorf("db: %s: %s", context, sqlite3_errmsg(conn->handle));
    }
    return mz_errorf("db: %s failed", context);
}

/* ---------- connection methods ---------- */

static Object* db_conn_query(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: query must be called on a connection object");
    if (conn->closed) return mz_errorf("db: connection is closed");
    const char* sql = mz_arg_string(args, 1);
    if (!sql) return mz_errorf("conn.query(sql[, params]): sql must be a string");
    Object* params = mz_argc(args) >= 3 ? mz_arg_array(args, 2) : NULL;

    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(conn->handle, sql, -1, &stmt, NULL) != SQLITE_OK) {
        return db_error(conn, "prepare");
    }
    char errbuf[512];
    if (db_bind_params(stmt, params, errbuf, sizeof(errbuf)) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return object_error_new(errbuf);
    }

    Object* rows = object_array_new(0);
    int count = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        Object* row = db_row_to_map(stmt);
        rows->as.array.elements = static_cast<Object**>(realloc(rows->as.array.elements, sizeof(Object*) * (size_t)(count + 1)));
        rows->as.array.elements[count++] = row;
        rows->as.array.count = count;
    }
    if (rc != SQLITE_DONE) {
        Object* e = db_error(conn, "step");
        sqlite3_finalize(stmt);
        object_free(rows);
        return e;
    }
    sqlite3_finalize(stmt);
    return rows;
}

static Object* db_conn_exec(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: exec must be called on a connection object");
    if (conn->closed) return mz_errorf("db: connection is closed");
    const char* sql = mz_arg_string(args, 1);
    if (!sql) return mz_errorf("conn.exec(sql[, params]): sql must be a string");
    Object* params = mz_argc(args) >= 3 ? mz_arg_array(args, 2) : NULL;

    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(conn->handle, sql, -1, &stmt, NULL) != SQLITE_OK) {
        return db_error(conn, "prepare");
    }
    char errbuf[512];
    if (db_bind_params(stmt, params, errbuf, sizeof(errbuf)) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return object_error_new(errbuf);
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
        Object* e = db_error(conn, "step");
        sqlite3_finalize(stmt);
        return e;
    }
    sqlite3_int64 changes = sqlite3_changes64(conn->handle);
    sqlite3_int64 last_id = sqlite3_last_insert_rowid(conn->handle);
    sqlite3_finalize(stmt);

    Object* info = object_map_new();
    map_set(info, "affected_rows", object_int_new((int)changes));
    map_set(info, "last_insert_id", object_int_new((int)last_id));
    return info;
}

static Object* db_conn_begin(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: begin must be called on a connection object");
    if (conn->closed) return mz_errorf("db: connection is closed");
    if (conn->in_transaction) return mz_errorf("db: transaction already in progress");
    char* errmsg = NULL;
    if (sqlite3_exec(conn->handle, "BEGIN", NULL, NULL, &errmsg) != SQLITE_OK) {
        Object* e = mz_errorf("db: begin failed: %s", errmsg ? errmsg : "unknown error");
        sqlite3_free(errmsg);
        return e;
    }
    conn->in_transaction = 1;
    return object_null_new();
}

static Object* db_conn_commit(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: commit must be called on a connection object");
    if (conn->closed) return mz_errorf("db: connection is closed");
    if (!conn->in_transaction) return mz_errorf("db: no transaction in progress");
    char* errmsg = NULL;
    if (sqlite3_exec(conn->handle, "COMMIT", NULL, NULL, &errmsg) != SQLITE_OK) {
        Object* e = mz_errorf("db: commit failed: %s", errmsg ? errmsg : "unknown error");
        sqlite3_free(errmsg);
        return e;
    }
    conn->in_transaction = 0;
    return object_null_new();
}

static Object* db_conn_rollback(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: rollback must be called on a connection object");
    if (conn->closed) return mz_errorf("db: connection is closed");
    if (!conn->in_transaction) return mz_errorf("db: no transaction in progress");
    char* errmsg = NULL;
    if (sqlite3_exec(conn->handle, "ROLLBACK", NULL, NULL, &errmsg) != SQLITE_OK) {
        Object* e = mz_errorf("db: rollback failed: %s", errmsg ? errmsg : "unknown error");
        sqlite3_free(errmsg);
        return e;
    }
    conn->in_transaction = 0;
    return object_null_new();
}

static Object* db_conn_migrate(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: migrate must be called on a connection object");
    if (conn->closed) return mz_errorf("db: connection is closed");
    Object* migrations = mz_arg_array(args, 1);
    if (!migrations) return mz_errorf("conn.migrate([{name, sql}, ...]): expected an array of migrations");

    /* Ensure the migrations bookkeeping table exists */
    char* errmsg = NULL;
    if (sqlite3_exec(conn->handle,
                     "CREATE TABLE IF NOT EXISTS _mozhi_migrations ("
                     "name TEXT PRIMARY KEY, applied_at TEXT NOT NULL)",
                     NULL, NULL, &errmsg) != SQLITE_OK) {
        Object* e = mz_errorf("db: migrate: %s", errmsg ? errmsg : "unknown error");
        sqlite3_free(errmsg);
        return e;
    }

    Object* applied = object_array_new(0);
    int applied_count = 0;
    int total = migrations->as.array.count;
    for (int i = 0; i < total; i++) {
        Object* m = migrations->as.array.elements[i];
        if (!m || m->type != OBJ_MAP) {
            object_free(applied);
            return mz_errorf("conn.migrate: migration %d must be a map with 'name' and 'sql'", i);
        }
        Object* name_v = map_get(m, "name");
        Object* sql_v = map_get(m, "sql");
        if (!name_v || name_v->type != OBJ_STRING || !sql_v || sql_v->type != OBJ_STRING) {
            object_free(applied);
            return mz_errorf("conn.migrate: migration %d needs string 'name' and 'sql' fields", i);
        }
        const char* name = name_v->as.string_val;

        /* Skip already-applied */
        sqlite3_stmt* stmt = NULL;
        if (sqlite3_prepare_v2(conn->handle,
                               "SELECT 1 FROM _mozhi_migrations WHERE name = ?", -1, &stmt, NULL) != SQLITE_OK) {
            object_free(applied);
            return db_error(conn, "prepare");
        }
        sqlite3_bind_text(stmt, 1, name, -1, SQLITE_TRANSIENT);
        int already = (sqlite3_step(stmt) == SQLITE_ROW);
        sqlite3_finalize(stmt);
        if (already) continue;

        /* Run inside a transaction */
        if (sqlite3_exec(conn->handle, "BEGIN", NULL, NULL, &errmsg) != SQLITE_OK) {
            object_free(applied);
            Object* e = mz_errorf("db: migrate begin failed: %s", errmsg ? errmsg : "unknown error");
            sqlite3_free(errmsg);
            return e;
        }
        char* sql_copy = strdup(sql_v->as.string_val);
        int rc = sqlite3_exec(conn->handle, sql_copy, NULL, NULL, &errmsg);
        free(sql_copy);
        if (rc != SQLITE_OK) {
            Object* e = mz_errorf("db: migration '%s' failed: %s", name, errmsg ? errmsg : "unknown error");
            sqlite3_free(errmsg);
            sqlite3_exec(conn->handle, "ROLLBACK", NULL, NULL, NULL);
            object_free(applied);
            return e;
        }
        sqlite3_stmt* ins = NULL;
        if (sqlite3_prepare_v2(conn->handle,
                               "INSERT INTO _mozhi_migrations(name, applied_at) VALUES (?, datetime('now'))",
                               -1, &ins, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ins, 1, name, -1, SQLITE_TRANSIENT);
            sqlite3_step(ins);
            sqlite3_finalize(ins);
        }
        if (sqlite3_exec(conn->handle, "COMMIT", NULL, NULL, &errmsg) != SQLITE_OK) {
            sqlite3_free(errmsg);
            object_free(applied);
            return mz_errorf("db: migrate commit failed");
        }
        applied->as.array.elements = static_cast<Object**>(realloc(applied->as.array.elements, sizeof(Object*) * (size_t)(applied_count + 1)));
        applied->as.array.elements[applied_count++] = object_string_new(name);
        applied->as.array.count = applied_count;
    }
    return applied;
}

static Object* db_conn_close(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: close must be called on a connection object");
    if (conn->closed) return object_null_new();
    if (conn->in_transaction) {
        sqlite3_exec(conn->handle, "ROLLBACK", NULL, NULL, NULL);
        conn->in_transaction = 0;
    }
    sqlite3_close_v2(conn->handle);
    conn->handle = NULL;
    conn->closed = 1;
    return object_null_new();
}

/* Connection property: path (property-style read: conn.path) */
static Object* db_conn_path(Object* args) {
    DbConn* conn = db_self(args);
    if (!conn) return mz_errorf("db: path must be called on a connection object");
    return object_string_new(conn->path);
}

static const NativeMethod g_db_conn_methods[] = {
    { "query",    db_conn_query },
    { "exec",     db_conn_exec },
    { "begin",    db_conn_begin },
    { "commit",   db_conn_commit },
    { "rollback", db_conn_rollback },
    { "migrate",  db_conn_migrate },
    { "close",    db_conn_close },
    { "path",     db_conn_path },
};

namespace { const NativeDef g_db_conn_def = {
    "db-connection",
    g_db_conn_methods,
    (int)(sizeof(g_db_conn_methods) / sizeof(g_db_conn_methods[0])),
    db_conn_destroy,
}; } // namespace

/* ---------- module-level API ---------- */

static Object* db_connect(Object* args) {
    Object* config = mz_arg_map(args, 0);
    if (!config) return mz_errorf("db.connect({driver, path}): expected a config map");
    char* driver = mz_map_get_string(config, "driver");
    char* path = mz_map_get_string(config, "path");
    if (!driver) { free(path); return mz_errorf("db.connect: missing 'driver' (supported: \"sqlite\")"); }
    if (strcmp(driver, "sqlite") != 0) {
        char bad_driver[64];
        snprintf(bad_driver, sizeof(bad_driver), "%s", driver);
        free(driver); free(path);
        return mz_errorf("db.connect: unsupported driver '%s' (supported: \"sqlite\")", bad_driver);
    }
    free(driver);
    if (!path) return mz_errorf("db.connect: missing 'path'");
    char abs_path[1024];
    if (path[0] == ':') {
        /* special names like :memory: pass through */
        snprintf(abs_path, sizeof(abs_path), "%s", path);
    } else {
        char errbuf[512];
        char* resolved = mz_fs_resolve(path, errbuf, sizeof(errbuf));
        if (!resolved) { free(path); return object_error_new(errbuf); }
        /* ensure the parent directory exists so first-run projects work
         * (e.g. data/ in a fresh checkout) */
        char parent[1024];
        snprintf(parent, sizeof(parent), "%s", resolved);
        char* slash = strrchr(parent, '/');
        if (slash && slash != parent) {
            *slash = 0;
            mkdir(parent, 0755);   /* no-op when it already exists */
            if (access(parent, W_OK) != 0) {
                char bad_path[512];
                snprintf(bad_path, sizeof(bad_path), "%s", path);
                free(resolved); free(path);
                return mz_errorf("db.connect: parent directory of '%s' is not writable", bad_path);
            }
        }
        snprintf(abs_path, sizeof(abs_path), "%s", resolved);
        free(resolved);
    }
    free(path);

    sqlite3* handle = NULL;
    if (sqlite3_open(abs_path, &handle) != SQLITE_OK) {
        Object* e = mz_errorf("db.connect: cannot open '%s': %s", abs_path,
                              handle ? sqlite3_errmsg(handle) : "out of memory");
        if (handle) sqlite3_close_v2(handle);
        return e;
    }
    sqlite3_busy_timeout(handle, 5000);
    sqlite3_exec(handle, "PRAGMA foreign_keys = ON;", NULL, NULL, NULL);
    sqlite3_exec(handle, "PRAGMA journal_mode = WAL;", NULL, NULL, NULL);

    DbConn* conn = static_cast<DbConn*>(calloc(1, sizeof(DbConn)));
    conn->handle = handle;
    conn->closed = 0;
    snprintf(conn->path, sizeof(conn->path), "%s", abs_path);
    return object_native_new(&g_db_conn_def, conn);
}

Object* mz_db_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "connect", object_builtin_new_fn("connect", db_connect));
    return object_module_new("db", menv);
}

#endif /* MOZHI_NO_DB */
