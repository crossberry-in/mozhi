/*
 * mz_history.cpp — Error history store (see include/mz_history.h).
 *
 * JSONL: one MzHistoryRecord per line. Append-only with pruning to
 * MZ_HISTORY_MAX records; writes are best-effort and never fatal so
 * diagnostics reporting can never break because of history problems.
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "mz_history.h"
#include "mz_errors.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

static int flag_off(const char* v) {
    return !v || !v[0] || strcmp(v, "0") == 0 || strcmp(v, "off") == 0 ||
           strcmp(v, "none") == 0;
}

int mz_history_enabled(void) {
    const char* no = getenv("MOZHI_NO_ERROR_HISTORY");
    if (no && no[0] && strcmp(no, "0") != 0) return 0;
    if (flag_off(getenv("MOZHI_ERROR_LOG"))) return 0;
    return 1;
}

const char* mz_history_path(char* buf, size_t buflen) {
    if (!mz_history_enabled()) { buf[0] = 0; return buf; }
    const char* log = getenv("MOZHI_ERROR_LOG");
    if (log && log[0]) { snprintf(buf, buflen, "%s", log); return buf; }
    const char* cache = getenv("XDG_CACHE_HOME");
    if (cache && cache[0]) {
        snprintf(buf, buflen, "%s/mozhi/errors.jsonl", cache);
    } else {
        const char* home = getenv("HOME");
        if (!home || !home[0]) { buf[0] = 0; return buf; }
        snprintf(buf, buflen, "%s/.cache/mozhi/errors.jsonl", home);
    }
    return buf;
}

char* mz_history_json_escape(const char* s) {
    /* same escaping rules as the central renderer */
    return mz_diag_json_escape(s);
}

static void record_ts(char* buf, size_t n) {
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(buf, n, "%Y-%m-%dT%H:%M:%SZ", &tmv);
}

static void mkdirs_for(const char* path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    char* slash = strrchr(tmp, '/');
    if (!slash) return;
    *slash = 0;
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

static void write_record(FILE* f, const MzHistoryRecord* r) {
    char* id   = mz_history_json_escape(r->id);
    char* ts   = mz_history_json_escape(r->ts);
    char* cmd  = mz_history_json_escape(r->cmd);
    char* code = mz_history_json_escape(r->code);
    char* uni  = mz_history_json_escape(r->unified);
    char* sev  = mz_history_json_escape(r->severity);
    char* file = mz_history_json_escape(r->file);
    char* msg  = mz_history_json_escape(r->message);
    char* rea  = mz_history_json_escape(r->reason);
    char* help = mz_history_json_escape(r->help);
    fprintf(f,
            "{\"id\":\"%s\",\"ts\":\"%s\",\"cmd\":\"%s\",\"code\":\"%s\","
            "\"unifiedCode\":\"%s\",\"severity\":\"%s\",\"file\":\"%s\","
            "\"line\":%d,\"column\":%d,\"message\":\"%s\",\"reason\":\"%s\","
            "\"help\":\"%s\",\"exitCode\":%d}\n",
            id, ts, cmd, code, uni, sev, file, r->line, r->column,
            msg, rea, help, r->exit_code);
    free(id); free(ts); free(cmd); free(code); free(uni);
    free(sev); free(file); free(msg); free(rea); free(help);
}

/* Parse one JSONL record line. Offsets use strlen() of the literal
 * patterns so the value start is always exact. */
static void parse_record_line(const char* line, MzHistoryRecord* r) {
    const char* v;
    if ((v = strstr(line, "\"id\":\"")))
        snprintf(r->id, sizeof(r->id), "%.*s", (int)strcspn(v + 6, "\""), v + 6);
    if ((v = strstr(line, "\"ts\":\"")))
        snprintf(r->ts, sizeof(r->ts), "%.*s", (int)strcspn(v + 6, "\""), v + 6);
    if ((v = strstr(line, "\"cmd\":\"")))
        snprintf(r->cmd, sizeof(r->cmd), "%.*s", (int)strcspn(v + 7, "\""), v + 7);
    if ((v = strstr(line, "\"code\":\"")))
        snprintf(r->code, sizeof(r->code), "%.*s", (int)strcspn(v + 8, "\""), v + 8);
    if ((v = strstr(line, "\"unifiedCode\":\"")))
        snprintf(r->unified, sizeof(r->unified), "%.*s", (int)strcspn(v + 15, "\""), v + 15);
    if ((v = strstr(line, "\"severity\":\"")))
        snprintf(r->severity, sizeof(r->severity), "%.*s", (int)strcspn(v + 12, "\""), v + 12);
    if ((v = strstr(line, "\"file\":\"")))
        snprintf(r->file, sizeof(r->file), "%.*s", (int)strcspn(v + 8, "\""), v + 8);
    if ((v = strstr(line, "\"line\":")))
        r->line = atoi(v + 7);
    if ((v = strstr(line, "\"column\":")))
        r->column = atoi(v + 9);
    if ((v = strstr(line, "\"message\":\"")))
        snprintf(r->message, sizeof(r->message), "%.*s", (int)strcspn(v + 11, "\""), v + 11);
    if ((v = strstr(line, "\"reason\":\"")))
        snprintf(r->reason, sizeof(r->reason), "%.*s", (int)strcspn(v + 10, "\""), v + 10);
    if ((v = strstr(line, "\"help\":\"")))
        snprintf(r->help, sizeof(r->help), "%.*s", (int)strcspn(v + 8, "\""), v + 8);
    if ((v = strstr(line, "\"exitCode\":")))
        r->exit_code = atoi(v + 11);
}

int mz_history_append(const MZDiagnostics* d, const char* cmd, int exit_code) {
    if (!d || !mz_history_enabled()) return 0;
    /* nothing to record: no active diagnostics at all */
    int active = 0;
    for (int i = 0; i < d->count; i++)
        if (!d->items[i].suppressed) active++;
    if (active == 0) return 0;

    char path[1024];
    mz_history_path(path, sizeof(path));
    if (!path[0]) return 0;

    /* load existing (for pruning + ID continuity) */
    MzHistoryRecord* old = NULL;
    int old_n = 0;
    {
        FILE* rf = fopen(path, "r");
        if (rf) {
            char line[2048];
            int cap = 64;
            old = (MzHistoryRecord*)malloc(sizeof(MzHistoryRecord) * (size_t)cap);
            while (fgets(line, sizeof(line), rf)) {
                if (old_n == cap) {
                    if (old_n >= MZ_HISTORY_MAX) break;
                    cap *= 2;
                    old = (MzHistoryRecord*)realloc(
                        old, sizeof(MzHistoryRecord) * (size_t)cap);
                }
                MzHistoryRecord* r = &old[old_n];
                memset(r, 0, sizeof(*r));
                parse_record_line(line, r);
                old_n++;
            }
            fclose(rf);
        }
    }

    /* next ID continues from the store */
    long long next_id = old_n + 1;

    /* rewrite the whole store: prune + append atomically-enough */
    mkdirs_for(path);
    FILE* f = fopen(path, "w");
    if (!f) { free(old); return 0; }

    int keep_from = old_n > MZ_HISTORY_MAX - active ? old_n - (MZ_HISTORY_MAX - active) : 0;
    for (int i = keep_from; i < old_n; i++)
        write_record(f, &old[i]);
    free(old);

    int written = 0;
    char ts[32];
    record_ts(ts, sizeof(ts));
    for (int i = 0; i < d->count; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->suppressed) continue;
        MzHistoryRecord r;
        memset(&r, 0, sizeof(r));
        snprintf(r.id, sizeof(r.id), "#%06lld",
                 it->error_id[0] ? atoll(it->error_id + 1) : next_id++);
        snprintf(r.ts, sizeof(r.ts), "%s", ts);
        snprintf(r.cmd, sizeof(r.cmd), "%s", cmd ? cmd : "run");
        snprintf(r.code, sizeof(r.code), "%s", it->code);
        const char* u = mz_errors_unified(it->code);
        snprintf(r.unified, sizeof(r.unified), "%s", u ? u : "");
        snprintf(r.severity, sizeof(r.severity), "%s", mz_severity_name(it->severity));
        snprintf(r.file, sizeof(r.file), "%s", it->file);
        r.line = it->line;
        r.column = it->column;
        snprintf(r.message, sizeof(r.message), "%s", it->title);
        snprintf(r.reason, sizeof(r.reason), "%s", it->reason);
        snprintf(r.help, sizeof(r.help), "%s", it->help);
        r.exit_code = exit_code;
        write_record(f, &r);
        written++;
    }
    fclose(f);
    return written;
}

int mz_history_count(void) {
    if (!mz_history_enabled()) return 0;
    char path[1024];
    mz_history_path(path, sizeof(path));
    if (!path[0]) return 0;
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    char line[2048];
    while (fgets(line, sizeof(line), f)) n++;
    fclose(f);
    return n;
}

int mz_history_load_all(MzHistoryRecord** out) {
    *out = NULL;
    if (!mz_history_enabled()) return 0;
    char path[1024];
    mz_history_path(path, sizeof(path));
    if (!path[0]) return 0;
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    int cap = 64, n = 0;
    MzHistoryRecord* recs =
        (MzHistoryRecord*)malloc(sizeof(MzHistoryRecord) * (size_t)cap);
    char line[2048];
    while (fgets(line, sizeof(line), f)) {
        if (n == cap) {
            cap *= 2;
            recs = (MzHistoryRecord*)realloc(
                recs, sizeof(MzHistoryRecord) * (size_t)cap);
        }
        MzHistoryRecord* r = &recs[n];
        memset(r, 0, sizeof(*r));
        parse_record_line(line, r);
        n++;
    }
    fclose(f);
    *out = recs;
    return n;
}

void mz_history_record_free(MzHistoryRecord* records) {
    free(records);
}

int mz_history_clear(void) {
    char path[1024];
    mz_history_path(path, sizeof(path));
    if (!path[0]) return 0;
    if (unlink(path) != 0 && errno != ENOENT) return 1;
    return 0;
}
