/*
 * mz_live.cpp — live development orchestrator: watcher loop, hot
 * restarts, TUI, diagnostics capture, live diff and the editor
 * protocol. See mz_live.h for the surface and docs/LIVE_DEV.md for the
 * user-facing contract.
 */
#include "mz_live.h"

#include "mz_diag.h"
#include "mz_diff.h"
#include "mz_output.h"
#include "mz_reload.h"
#include "mz_ttyui.h"
#include "mz_watch.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* ================= small utilities ================= */

static long long steady_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int ends_with(const char* s, const char* suffix) {
    if (!s || !suffix) return 0;
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

static int read_file_all(const char* path, char** out) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long sz = ftell(f);
    if (sz < 0 || sz > 32 * 1024 * 1024) { fclose(f); return 0; }
    rewind(f);
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return 0; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;
    *out = buf;
    return 1;
}

static int write_file_atomic(const char* path, const char* data) {
    char tmp[PATH_MAX + 32];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE* f = fopen(tmp, "wb");
    if (!f) return 0;
    size_t len = strlen(data);
    int ok = fwrite(data, 1, len, f) == len;
    fclose(f);
    if (!ok) { unlink(tmp); return 0; }
    if (rename(tmp, path) != 0) { unlink(tmp); return 0; }
    return 1;
}

static int is_regular_file(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static void fmt_duration(long long ms, char* out, size_t cap) {
    if (ms < 0) ms = 0;
    long long s = ms / 1000;
    snprintf(out, cap, "%02lld:%02lld:%02lld", s / 3600, (s / 60) % 60, s % 60);
}

/* ================= option defaults ================= */

void mz_live_options_init(MzLiveOptions* opt) {
    memset(opt, 0, sizeof(*opt));
    opt->watch = 1;
    opt->debounce_ms = 250;
    opt->stable_ms = 150;
    opt->color = -1;
    opt->panel_tail = 10;
}

/* ================= snapshot store ================= */

void mz_live_snapshot_path(const char* abs_path, char* out, size_t cap) {
    const char* home = getenv("MOZHI_HOME");
    char base[PATH_MAX];
    if (home && home[0]) {
        snprintf(base, sizeof(base), "%s", home);
    } else {
        const char* h = getenv("HOME");
        snprintf(base, sizeof(base), "%s/.mozhi", h && h[0] ? h : ".");
    }
    char key[PATH_MAX];
    snprintf(key, sizeof(key), "%s", abs_path);
    for (char* p = key; *p; p++) {
        if (*p == '/' || *p == ' ' || *p == '~') *p = '_';
    }
    snprintf(out, cap, "%s/live/%s.last", base, key);
}

void mz_live_snapshot_store(const char* abs_path, const char* content) {
    char sp[PATH_MAX + 64];
    mz_live_snapshot_path(abs_path, sp, sizeof(sp));
    /* ensure <dir>/live exists */
    char dir[PATH_MAX + 32];
    snprintf(dir, sizeof(dir), "%s", sp);
    char* slash = strrchr(dir, '/');
    if (slash) {
        *slash = 0;
        /* mkdir -p the parent chain (up to two levels) */
        char* sub = strrchr(dir, '/');
        if (sub) {
            *sub = 0;
            mkdir(dir, 0755);
            *sub = '/';
        }
        mkdir(dir, 0755);
    }
    write_file_atomic(sp, content);
}

char* mz_live_snapshot_load(const char* abs_path) {
    char sp[PATH_MAX + 64];
    mz_live_snapshot_path(abs_path, sp, sizeof(sp));
    char* data = NULL;
    if (!read_file_all(sp, &data)) return NULL;
    return data;
}

/* ================= dependency scan ================= */

/* Collect local file imports referenced by a Mozhi source file: lines
 * containing an import keyword and a double-quoted path ending in
 * .mz. Paths resolve relative to the importing file's directory.
 * Writes up to max absolute paths into out; returns the count. */
static int scan_imports(const char* src, const char* src_dir,
                        char out[][PATH_MAX], int max) {
    int n = 0;
    const char* p = src;
    while (p && *p && n < max) {
        const char* eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[1024];
        size_t take = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
        memcpy(line, p, take);
        line[take] = 0;
        if (strstr(line, "import") && strchr(line, '"')) {
            const char* q1 = strchr(line, '"');
            const char* q2 = q1 ? strchr(q1 + 1, '"') : NULL;
            if (q1 && q2 && q2 > q1 + 1) {
                size_t pl = (size_t)(q2 - q1 - 1);
                if (pl < PATH_MAX) {
                    char rel[PATH_MAX];
                    memcpy(rel, q1 + 1, pl);
                    rel[pl] = 0;
                    if (ends_with(rel, ".mz") && !strchr(rel, '$')) {
                        char cand[PATH_MAX];
                        if (rel[0] == '/')
                            snprintf(cand, sizeof(cand), "%s", rel);
                        else
                            snprintf(cand, sizeof(cand), "%s/%s", src_dir, rel);
                        char resolved[PATH_MAX];
                        if (realpath(cand, resolved)) {
                            int dup = 0;
                            for (int i = 0; i < n; i++)
                                if (strcmp(out[i], resolved) == 0) dup = 1;
                            if (!dup) {
                                snprintf(out[n], PATH_MAX, "%s", resolved);
                                n++;
                            }
                        }
                    }
                }
            }
        }
        p = eol ? eol + 1 : NULL;
    }
    return n;
}

/* ================= diagnostics capture ================= */

#define MZ_LIVE_MAX_DIAGS 64

typedef struct {
    char severity[16];
    char code[24];
    char title[192];
    char file[256];
    int  line;
    int  column;
} LiveDiag;

typedef struct {
    LiveDiag items[MZ_LIVE_MAX_DIAGS];
    int count;
    long long run;
} DiagSet;

/* parse the rendered diagnostics the child writes on stderr:
 *   error[CODE]: title
 *     --> file:line:col */
static void diagset_parse_text(DiagSet* ds, const char* text) {
    ds->count = 0;
    const char* p = text;
    while (p && *p && ds->count < MZ_LIVE_MAX_DIAGS) {
        const char* eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        size_t take = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
        memcpy(line, p, take);
        line[take] = 0;
        static const char* const SEVS[] = { "error", "warning", "info", "hint" };
        for (int s = 0; s < 4; s++) {
            char prefix[40];
            snprintf(prefix, sizeof(prefix), "%s[", SEVS[s]);
            const char* hit = strstr(line, prefix);
            if (hit != line) continue;
            LiveDiag* d = &ds->items[ds->count];
            memset(d, 0, sizeof(*d));
            snprintf(d->severity, sizeof(d->severity), "%s", SEVS[s]);
            const char* cb = strchr(line, '[');
            const char* ce = strchr(cb, ']');
            size_t cl = (size_t)(ce - cb - 1);
            if (cl >= sizeof(d->code)) cl = sizeof(d->code) - 1;
            memcpy(d->code, cb + 1, cl);
            d->code[cl] = 0;
            const char* colon = strstr(ce, "]: ");
            if (colon) {
                snprintf(d->title, sizeof(d->title), "%s", colon + 3);
                char* nl = strchr(d->title, '\n');
                if (nl) *nl = 0;
            }
            /* look ahead for the --> line */
            const char* q = eol ? eol + 1 : NULL;
            if (q) {
                const char* qeol = strchr(q, '\n');
                size_t qlen = qeol ? (size_t)(qeol - q) : strlen(q);
                char qline[512];
                size_t qtake = qlen < sizeof(qline) - 1 ? qlen : sizeof(qline) - 1;
                memcpy(qline, q, qtake);
                qline[qtake] = 0;
                const char* arrow = strstr(qline, "-->");
                if (arrow) {
                    char spec[512];
                    snprintf(spec, sizeof(spec), "%s", arrow + 3);
                    char* sp = spec;
                    while (*sp == ' ') sp++;
                    char* lastcolon2 = strrchr(sp, ':');
                    if (lastcolon2) {
                        char* lastcolon1 = NULL;
                        for (char* t = sp; t < lastcolon2; t++)
                            if (*t == ':') lastcolon1 = t;
                        if (lastcolon1) {
                            *lastcolon1 = 0;
                            d->line = atoi(lastcolon1 + 1);
                            *lastcolon2 = 0;
                            d->column = atoi(lastcolon2 + 1);
                        } else {
                            *lastcolon2 = 0;
                        }
                        snprintf(d->file, sizeof(d->file), "%s", sp);
                    }
                }
            }
            ds->count++;
            break;
        }
        p = eol ? eol + 1 : NULL;
    }
}

static int diagset_same(const DiagSet* a, const DiagSet* b) {
    if (a->count != b->count) return 0;
    for (int i = 0; i < a->count; i++) {
        if (strcmp(a->items[i].code, b->items[i].code) != 0) return 0;
        if (strcmp(a->items[i].file, b->items[i].file) != 0) return 0;
        if (a->items[i].line != b->items[i].line) return 0;
        if (strcmp(a->items[i].title, b->items[i].title) != 0) return 0;
    }
    return 1;
}

/* minimal JSON scanner for the child's --json diagnostics document
 * (schema mozhi.diagnostics.v1) used by --protocol mode */
static const char* json_find_string(const char* doc, const char* key,
                                    char* out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\": \"", key);
    const char* hit = strstr(doc, pat);
    if (!hit) {
        snprintf(pat, sizeof(pat), "\"%s\":\"", key);
        hit = strstr(doc, pat);
        if (!hit) return NULL;
    }
    const char* s = hit + strlen(pat);
    size_t i = 0;
    while (*s && i < cap - 1) {
        if (*s == '\\' && s[1]) {
            char c = s[1];
            out[i++] = c == 'n' ? '\n' : c == 't' ? '\t' : c;
            s += 2;
            continue;
        }
        if (*s == '"') break;
        out[i++] = *s++;
    }
    out[i] = 0;
    return s;
}

static const char* json_find_int(const char* doc, const char* key, int* out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\": ", key);
    const char* hit = strstr(doc, pat);
    if (!hit) {
        snprintf(pat, sizeof(pat), "\"%s\":", key);
        hit = strstr(doc, pat);
        if (!hit) return NULL;
    }
    hit += strlen(pat);
    while (*hit == ' ') hit++;
    if (*hit == '"') return NULL;
    *out = atoi(hit);
    return hit;
}

static void diagset_parse_json(DiagSet* ds, const char* doc) {
    ds->count = 0;
    const char* p = doc;
    while (p && ds->count < MZ_LIVE_MAX_DIAGS) {
        char pat[40];
        snprintf(pat, sizeof(pat), "\"code\": \"");
        const char* c1 = strstr(p, pat);
        if (!c1) {
            snprintf(pat, sizeof(pat), "\"code\":\"");
            c1 = strstr(p, pat);
        }
        if (!c1) break;
        LiveDiag* d = &ds->items[ds->count];
        memset(d, 0, sizeof(*d));
        const char* code_s = json_find_string(c1, "code", d->code, sizeof(d->code));
        if (code_s) {
            json_find_string(c1, "severity", d->severity, sizeof(d->severity));
            json_find_string(c1, "file", d->file, sizeof(d->file));
            json_find_string(c1, "message", d->title, sizeof(d->title));
            json_find_int(c1, "line", &d->line);
            json_find_int(c1, "column", &d->column);
            ds->count++;
        }
        p = c1 + 6;
    }
}

/* ================= live session state ================= */

typedef enum {
    LIVE_STATUS_RUNNING = 0,
    LIVE_STATUS_EXITED,
    LIVE_STATUS_FAILED,
    LIVE_STATUS_CRASHED,
    LIVE_STATUS_CANCELED,
    LIVE_STATUS_WATCHING
} LiveStatus;

struct LiveSession {
    MzLiveOptions opt;
    char path[PATH_MAX];
    char path_abs[PATH_MAX];
    int  is_mzx;
    char self_exe[PATH_MAX];

    MzWatcher* watcher;
    MzRunManager* mgr;
    MzRunOutput* out;

    volatile sig_atomic_t sig_flag;
    volatile sig_atomic_t sig_count;
    int sig_pipe[2];

    /* previous run content for the live diff */
    char* last_content;

    /* diagnostics */
    DiagSet prev_diags;
    DiagSet last_diags;
    int have_prev_diags;

    /* stats */
    int restarts;
    int ever_failed;

    /* protocol */
    FILE* proto_out;   /* stdout when protocol mode */
    int proto_child_json;

    /* live status snapshot for the TUI */
    LiveStatus status;
    long long run_started_ms;
    long long run_finished_ms;
    long long last_exit_code;
    char last_sig[24];

    pthread_mutex_t lock;
};

/* colors (panel mode draws on stderr only when the ttyui gate passes) */
static int ui_allowed(LiveSession* s) {
    if (s->opt.no_ui || s->opt.protocol) return 0;
    return mz_ttyui_enabled();
}

static void emit_event(LiveSession* s, const char* type, const char* extra_json) {
    if (!s->opt.protocol || !s->proto_out) return;
    char* esc_type = mz_diag_json_escape(type);
    fprintf(s->proto_out, "{\"schema\":\"mozhi.live.v1\",\"event\":\"%s\",\"time_ms\":%lld",
            esc_type ? esc_type : type, steady_ms());
    free(esc_type);
    if (extra_json && extra_json[0]) fprintf(s->proto_out, ",%s", extra_json);
    fprintf(s->proto_out, "}\n");
    fflush(s->proto_out);
}

/* ================= protocol commands =================
 *
 * Editors send one JSON object per line on stdin:
 *   {"cmd":"clear"}    drop the output history (live.clear event)
 *   {"cmd":"restart"}  stop + rerun the current program
 *   {"cmd":"stop"}     graceful shutdown (like Ctrl+C)
 * Unknown lines are ignored; the input is never treated as a shell.
 */
static void drain_commands(LiveSession* s, int* shutdown, int* restart_req) {
    char line[512];
    for (;;) {
        ssize_t n = read(STDIN_FILENO, line, sizeof(line) - 1);
        if (n <= 0) return;
        line[n] = 0;
        if (strstr(line, "stop")) {
            *shutdown = 1;
        } else if (strstr(line, "restart")) {
            *restart_req = 1;
            s->restarts++;
            emit_event(s, "watch.event", "\"kind\":\"manual restart\",\"path\":\"\"");
        } else if (strstr(line, "clear")) {
            mz_output_clear(s->out);
            emit_event(s, "live.clear", NULL);
        }
    }
}

/* ================= TUI (stderr, ttyui-gated) ================= */

static const char* status_word(LiveStatus st) {
    switch (st) {
        case LIVE_STATUS_RUNNING: return "RUNNING";
        case LIVE_STATUS_EXITED: return "EXITED";
        case LIVE_STATUS_FAILED: return "FAILED";
        case LIVE_STATUS_CRASHED: return "CRASHED";
        case LIVE_STATUS_CANCELED: return "STOPPING";
        case LIVE_STATUS_WATCHING: return "WATCHING";
    }
    return "?";
}

static const char* status_color(int allowed, LiveStatus st) {
    if (!allowed) return "";
    switch (st) {
        case LIVE_STATUS_RUNNING: return "\033[36m";     /* cyan */
        case LIVE_STATUS_EXITED: return "\033[32m";      /* green */
        case LIVE_STATUS_FAILED: return "\033[31m";      /* red */
        case LIVE_STATUS_CRASHED: return "\033[31m";     /* red */
        case LIVE_STATUS_CANCELED: return "\033[33m";    /* yellow */
        case LIVE_STATUS_WATCHING: return "\033[90m";    /* gray */
    }
    return "";
}

static const char* C_RESET(int allowed) { return allowed ? "\033[0m" : ""; }
static const char* C_DIM(int allowed) { return allowed ? "\033[90m" : ""; }
static const char* C_BOLD(int allowed) { return allowed ? "\033[1m" : ""; }
static const char* C_GREEN(int allowed) { return allowed ? "\033[32m" : ""; }
static const char* C_RED(int allowed) { return allowed ? "\033[31m" : ""; }
static const char* C_YELLOW(int allowed) { return allowed ? "\033[33m" : ""; }
static const char* C_CYAN(int allowed) { return allowed ? "\033[36m" : ""; }

static void tui_header(LiveSession* s, FILE* err) {
    int a = ui_allowed(s);
    if (!a) return;
    fprintf(err, "\n");
    fprintf(err, "%s╔══════════════════════════════════════╗%s\n",
            C_BOLD(a), C_RESET(a));
    fprintf(err, "%s║%s%s       MOZHI LIVE DEVELOPMENT       %s%s║%s\n",
            C_BOLD(a), C_RESET(a), C_CYAN(a), C_RESET(a), C_BOLD(a), C_RESET(a));
    fprintf(err, "%s╚══════════════════════════════════════╝%s\n",
            C_BOLD(a), C_RESET(a));
}

static void tui_status_block(LiveSession* s, FILE* err, const MzRunInfo* info) {
    int a = ui_allowed(s);
    if (!a) return;
    char dur[24];
    long long elapsed = (s->status == LIVE_STATUS_RUNNING)
                            ? steady_ms() - s->run_started_ms
                            : (s->run_finished_ms - s->run_started_ms);
    fmt_duration(elapsed, dur, sizeof(dur));
    fprintf(err, "  %sFILE%s       %s%s%s\n", C_DIM(a), C_RESET(a),
            C_BOLD(a), s->path, C_RESET(a));
    fprintf(err, "  %sSTATUS%s     %s● %s%s\n", C_DIM(a), C_RESET(a),
            status_color(a, s->status), status_word(s->status), C_RESET(a));
    fprintf(err, "  %sWATCH%s      %s%s%s\n", C_DIM(a), C_RESET(a),
            s->opt.watch ? C_GREEN(a) : C_DIM(a),
            s->opt.watch ? "ENABLED" : "OFF", C_RESET(a));
    fprintf(err, "  %sPID%s        %s%lld%s\n", C_DIM(a), C_RESET(a),
            C_BOLD(a), info && info->pid > 0 ? info->pid : 0, C_RESET(a));
    fprintf(err, "  %sRUN TIME%s   %s\n", C_DIM(a), C_RESET(a), dur);
    if (s->restarts)
        fprintf(err, "  %sRESTARTS%s   %d%s\n", C_DIM(a), C_RESET(a), s->restarts,
                C_RESET(a));
    fprintf(err, "  %s── LIVE OUTPUT ────────────────────────%s\n",
            C_DIM(a), C_RESET(a));
    fflush(err);
}

static void tui_watcher_event(LiveSession* s, FILE* err, const char* line) {
    int a = ui_allowed(s);
    if (!a) return;
    fprintf(err, "  %s✓ %s%s\n", C_GREEN(a), line, C_RESET(a));
    fflush(err);
}

static void tui_diagnostics(LiveSession* s, FILE* err, const DiagSet* ds,
                            int unchanged_from_prev) {
    int a = ui_allowed(s);
    if (!a) return;
    fprintf(err, "  %s── DIAGNOSTICS ────────────────────────%s\n", C_DIM(a), C_RESET(a));
    if (ds->count == 0) {
        fprintf(err, "  %sNo errors%s\n", C_GREEN(a), C_RESET(a));
    } else {
        if (unchanged_from_prev) {
            fprintf(err, "  %s%d diagnostic(s), unchanged from previous run%s\n",
                    C_YELLOW(a), ds->count, C_RESET(a));
        } else {
            int shown = ds->count < s->opt.panel_tail ? ds->count : s->opt.panel_tail;
            for (int i = 0; i < shown; i++) {
                const LiveDiag* d = &ds->items[i];
                int is_err = strcmp(d->severity, "error") == 0;
                fprintf(err, "  %s%s[%s]%s %s%s:%d:%d%s  %s%s%s\n",
                        is_err ? C_RED(a) : C_YELLOW(a), d->severity, d->code,
                        C_RESET(a), C_BOLD(a), d->file, d->line,
                        d->column > 0 ? d->column : 1, C_RESET(a),
                        is_err ? C_RED(a) : C_YELLOW(a), d->title, C_RESET(a));
            }
            if (ds->count > shown)
                fprintf(err, "  %s… %d more%s\n", C_DIM(a), ds->count - shown,
                        C_RESET(a));
        }
    }
    fflush(err);
}

static void tui_footer(LiveSession* s, FILE* err) {
    int a = ui_allowed(s);
    if (!a) return;
    fprintf(err, "  %s────────────────────────────────────────%s\n", C_DIM(a), C_RESET(a));
    fprintf(err, "  %s%s%s\n", C_DIM(a),
            s->opt.watch ? "Watching for changes...  Ctrl+C  Stop"
                         : "Ctrl+C  Stop",
            C_RESET(a));
    fflush(err);
}

static void tui_result_line(LiveSession* s, FILE* err, const MzRunInfo* info) {
    int a = ui_allowed(s);
    if (!a) return;
    char dur[24];
    fmt_duration(info->ended_ms - info->started_ms, dur, sizeof(dur));
    const char* color = status_color(a, s->status);
    fprintf(err, "  %s● %s%s%s  %sexit %d%s  %s(%s)%s\n",
            color, status_word(s->status), C_RESET(a), "",
            C_BOLD(a), info->exit_code, C_RESET(a),
            C_DIM(a), dur, C_RESET(a));
    if (s->status == LIVE_STATUS_CRASHED)
        fprintf(err, "  %sterminated by signal %s%s\n", C_RED(a), s->last_sig,
                C_RESET(a));
    fflush(err);
}

/* ================= live diff ================= */

/* Show the diff that triggered a restart (previous live-executed
 * version vs the current file) and update the stored pre-change
 * snapshot. Only the entry file is diffed; import changes restart
 * without a diff block. */
static void live_show_diff(LiveSession* s, FILE* err) {
    if (s->is_mzx) return;
    char* cur = NULL;
    if (!read_file_all(s->path_abs, &cur)) return;
    const char* old_text = s->last_content ? s->last_content : "";
    MzDiff d;
    if (mz_diff_compute(old_text, cur, &d) == 0) {
        if (s->opt.protocol) {
            char extra[160];
            snprintf(extra, sizeof(extra),
                     "\"added\":%d,\"removed\":%d,\"changed\":%s",
                     d.added, d.removed,
                     (d.added || d.removed) ? "true" : "false");
            emit_event(s, "diff.update", extra);
        } else if (s->opt.diff_live || ui_allowed(s)) {
            int a = ui_allowed(s);
            int color = s->opt.color >= 0 ? s->opt.color : a;
            FILE* out = err;
            fprintf(out, "  %s── LIVE DIFF ──────────────────────────%s\n",
                    C_DIM(a), C_RESET(a));
            mz_diff_render(out, &d, color, 1, 24);
        }
        mz_diff_free(&d);
    }
    /* keep the pre-change version for the next diff and for `mz diff` */
    mz_live_snapshot_store(s->path_abs, old_text);
    free(s->last_content);
    s->last_content = cur;
}


/* ================= signal handling ================= */

/* the session pointer is passed via a file-scope static because
 * signal handlers have no user data; there is exactly one live
 * session per process */
static int g_sigpipe_w = -1;

static void live_signal_handler(int sig) {
    (void)sig;
    if (g_sigpipe_w >= 0) {
        char b = (char)sig;
        ssize_t rc = write(g_sigpipe_w, &b, 1);
        (void)rc;
    }
}

static void install_signals(LiveSession* s) {
    (void)s;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = live_signal_handler;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    /* SIGPIPE must not kill us when the child's pipe closes */
    signal(SIGPIPE, SIG_IGN);
}

static void restore_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_DFL;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_DFL);
    g_sigpipe_w = -1;
}

/* ================= run completion callback ================= */

static void on_run_done(void* user, const MzRunInfo* info) {
    LiveSession* s = (LiveSession*)user;
    pthread_mutex_lock(&s->lock);
    switch (info->state) {
        case MZ_RUN_EXITED: s->status = LIVE_STATUS_EXITED; break;
        case MZ_RUN_FAILED: s->status = LIVE_STATUS_FAILED; break;
        case MZ_RUN_CRASHED: s->status = LIVE_STATUS_CRASHED; break;
        default: s->status = LIVE_STATUS_CANCELED; break;
    }
    s->run_finished_ms = steady_ms();
    s->last_exit_code = info->exit_code;
    if (info->state == MZ_RUN_CRASHED)
        snprintf(s->last_sig, sizeof(s->last_sig), "%d", info->term_sig);
    pthread_mutex_unlock(&s->lock);
    /* stop live forwarding for this generation: late bytes go to
       history only, never attributed to the next run */
    mz_output_close_run(s->out, info->generation);
}


/* per-watched-file content hashes: "unchanged content" suppression */
struct LiveFileHash {
    char path[PATH_MAX];
    unsigned long long h;
    int have;
};
static LiveFileHash g_live_hashes[64];
static int g_live_hash_count = 0;

static int live_hash_slot(const char* path) {
    for (int i = 0; i < g_live_hash_count; i++)
        if (strcmp(g_live_hashes[i].path, path) == 0) return i;
    if (g_live_hash_count >= 64) return -1;
    int slot = g_live_hash_count++;
    snprintf(g_live_hashes[slot].path, PATH_MAX, "%s", path);
    g_live_hashes[slot].have = 0;
    g_live_hashes[slot].h = 0;
    return slot;
}

/* returns 1 when the content is NEW (a real change), updates the table */
static int live_hash_changed(const char* path, unsigned long long h) {
    if (h == 0) return 1; /* unreadable: treat as a change */
    int slot = live_hash_slot(path);
    if (slot < 0) return 1;
    if (!g_live_hashes[slot].have || g_live_hashes[slot].h != h) {
        g_live_hashes[slot].have = 1;
        g_live_hashes[slot].h = h;
        return 1;
    }
    return 0; /* identical content */
}

/* ================= main live loop ================= */

int mz_live_run_file(const char* path, const MzLiveOptions* opt,
                     const char* argv0, int argc, char** argv) {
    LiveSession s;
    memset(&s, 0, sizeof(s));
    s.opt = *opt;
    snprintf(s.path, sizeof(s.path), "%s", path);
    if (!realpath(path, s.path_abs)) {
        MZDiagnostics d;
        mz_diag_init(&d);
        mz_diag_set_output_mode(&d, 0, opt->color == 1 ? 1 : 0, 0);
        mz_diag_emit_code(&d, "CLI001", 0, 0, 0, 0, "cannot open file '%s'", path);
        mz_diag_finalize(&d);
        mz_diag_render(&d, stderr);
        mz_diag_free(&d);
        return 1;
    }
    s.is_mzx = ends_with(s.path, ".mzx");
    /* MZX magic check for non-.mzx names */
    if (!s.is_mzx) {
        FILE* f = fopen(s.path_abs, "rb");
        if (f) {
            char magic[4] = { 0, 0, 0, 0 };
            size_t rd = fread(magic, 1, 4, f);
            fclose(f);
            if (rd == 4 && magic[0] == 'M' && magic[1] == 'Z' &&
                magic[2] == 'X' && magic[3] == 0)
                s.is_mzx = 1;
        }
    }
    if (!mz_reload_self_exe(s.self_exe, sizeof(s.self_exe), argv0)) {
        fprintf(stderr, "mozhi dev: cannot resolve the interpreter path\n");
        return 1;
    }

    s.watcher = mz_watch_create();
    s.mgr = mz_reload_create();
    s.out = mz_output_create();
    pthread_mutex_init(&s.lock, NULL);
    if (!s.watcher || !s.mgr || !s.out) {
        mz_watch_free(s.watcher);
        mz_reload_free(s.mgr);
        mz_output_free(s.out);
        fprintf(stderr, "mozhi dev: out of memory\n");
        return 1;
    }
    if (pipe(s.sig_pipe) != 0) {
        s.sig_pipe[0] = s.sig_pipe[1] = -1;
    } else {
        fcntl(s.sig_pipe[0], F_SETFL, O_NONBLOCK);
        fcntl(s.sig_pipe[1], F_SETFL, O_NONBLOCK);
        g_sigpipe_w = s.sig_pipe[1];
    }
    s.proto_out = s.opt.protocol ? stdout : NULL;
    s.proto_child_json = s.opt.protocol ? 1 : 0;
    if (s.opt.protocol) {
        /* non-blocking command input; never blocks the live loop */
        fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK);
    }
    s.status = LIVE_STATUS_WATCHING;
    install_signals(&s);
    mz_reload_on_done(s.mgr, on_run_done, &s);

    FILE* err = stderr;

    /* ---- MZX runner resolution ---- */
    char runner[PATH_MAX];
    runner[0] = 0;
    if (s.is_mzx) {
        const char* env_runner = getenv("MOZHI_MZX_RUNNER");
        if (env_runner && env_runner[0] && is_regular_file(env_runner)) {
            snprintf(runner, sizeof(runner), "%s", env_runner);
        }
#ifdef MZ_HAVE_MZX
        if (!runner[0]) snprintf(runner, sizeof(runner), "%s", s.self_exe);
#endif
        if (!runner[0]) {
            MZDiagnostics d;
            mz_diag_init(&d);
            mz_diag_set_output_mode(&d, 0, opt->color == 1 ? 1 : 0, 0);
            mz_diag_emit_code(&d, "MZDV001", 0, 0, 0, 0,
                              "no MZX runner available for '%s'", s.path);
            mz_diag_set_help(&d,
                             "this interpreter build cannot execute MZX programs; "
                             "install the experimental native toolchain and set "
                             "MOZHI_MZX_RUNNER to it, or run 'mz dev %s' on source",
                             s.path);
            mz_diag_finalize(&d);
            mz_diag_render(&d, stderr);
            mz_diag_free(&d);
            mz_watch_free(s.watcher);
            mz_reload_free(s.mgr);
            mz_output_free(s.out);
            restore_signals();
            return 1;
        }
    }

    /* ---- initial watch registration ---- */
    char* content0 = NULL;
    if (!s.is_mzx && read_file_all(s.path_abs, &content0)) {
        mz_live_snapshot_store(s.path_abs, content0);
        if (!s.last_content) s.last_content = content0;
        else free(content0), content0 = NULL;
        /* baseline: the startup content is the known state, so writing
           the same bytes back must not restart (spec 4.12) */
        g_live_hash_count = 0;
        live_hash_slot(s.path_abs);
        g_live_hashes[0].h = mz_reload_content_hash(s.path_abs);
        g_live_hashes[0].have = 1;
    }
    {
        /* watch entry + project files + imports */
        mz_watch_add_file(s.watcher, s.path_abs);
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", s.path_abs);
        char* slash = strrchr(dir, '/');
        if (slash) *slash = 0;
        char toml[PATH_MAX];
        snprintf(toml, sizeof(toml), "%s/mozhi.toml", dir);
        if (is_regular_file(toml)) mz_watch_add_file(s.watcher, toml);
        if (content0 || s.last_content) {
            char imports[64][PATH_MAX];
            int ni = scan_imports(s.last_content ? s.last_content : content0,
                                  dir, imports, 64);
            for (int i = 0; i < ni; i++) mz_watch_add_file(s.watcher, imports[i]);
        }
        if (mz_watch_truncated(s.watcher))
            fprintf(err, "  %s(mozhi dev: watch list truncated at resource cap)%s\n",
                    C_DIM(ui_allowed(&s)), C_RESET(ui_allowed(&s)));
    }

    if (s.opt.protocol) {
        char extra[PATH_MAX * 2 + 128];
        char* escp = mz_diag_json_escape(s.path_abs);
        snprintf(extra, sizeof(extra),
                 "\"file\":\"%s\",\"watch\":%s", escp ? escp : s.path_abs,
                 s.opt.watch ? "true" : "false");
        free(escp);
        emit_event(&s, "live.started", extra);
    }

    /* ---- run loop ---- */
    int exit_code = 0;
    long long generation = 0;
    int restart_requested = 0;
    long long emitted_lines = 0; /* protocol: history lines already sent */
    int shutdown = 0;

    for (;;) {
        /* ---- (re)start the child ---- */
        char** child_argv;
        int child_argc;
        if (s.is_mzx) {
            child_argc = 2 + argc;
            child_argv = (char**)calloc((size_t)child_argc + 1, sizeof(char*));
            if (!child_argv) { exit_code = 1; break; }
            child_argv[0] = strdup(runner);
            child_argv[1] = strdup(s.path_abs);
            for (int i = 0; i < argc; i++) child_argv[2 + i] = strdup(argv[i]);
        } else {
            child_argc = 3 + (s.proto_child_json ? 1 : 0) + argc;
            child_argv = (char**)calloc((size_t)child_argc + 1, sizeof(char*));
            if (!child_argv) { exit_code = 1; break; }
            int w = 0;
            child_argv[w++] = strdup(s.self_exe);
            if (s.proto_child_json) child_argv[w++] = strdup("--json");
            child_argv[w++] = strdup("run");
            child_argv[w++] = strdup(s.path_abs);
            for (int i = 0; i < argc; i++) child_argv[w++] = strdup(argv[i]);
            child_argc = w;
        }

        MzRunInfo info;
        if (mz_reload_spawn(s.mgr, child_argv, child_argc, &info) != 0) {
            fprintf(stderr, "mozhi dev: cannot spawn the program process\n");
            exit_code = 1;
            for (int i = 0; child_argv[i]; i++) free(child_argv[i]);
            free(child_argv);
            break;
        }
        generation = info.generation;
        restart_requested = 0; /* consumed by this spawn */
        emitted_lines = 0;
        if (s.opt.protocol) {
            /* protocol mode: output reaches editors as run.output events,
               never mixed with raw bytes on stdout */
            mz_output_set_sink(s.out, NULL, NULL, 0);
        } else {
            /* attach the live sink BEFORE any pump can observe bytes */
            mz_output_set_sink(s.out, stdout, stderr, 1);
        }
        if (mz_output_pump_start(s.out, info.stdout_fd, 0, generation) != 0)
            close(info.stdout_fd);
        if (mz_output_pump_start(s.out, info.stderr_fd, 1, generation) != 0)
            close(info.stderr_fd);

        pthread_mutex_lock(&s.lock);
        s.status = LIVE_STATUS_RUNNING;
        s.run_started_ms = steady_ms();
        s.run_finished_ms = 0;
        pthread_mutex_unlock(&s.lock);

        if (s.opt.protocol) {
            char extra[128];
            snprintf(extra, sizeof(extra),
                     "\"run\":%lld,\"pid\":%lld", generation, (long long)info.pid);
            emit_event(&s, "run.started", extra);
        } else {
            tui_header(&s, err);
            tui_status_block(&s, err, &info);
        }

        for (int i = 0; child_argv[i]; i++) free(child_argv[i]);
        free(child_argv);

        /* ---- watch while this generation lives ---- */
        int child_done = 0;
        while (!child_done) {
            /* signals? */
            char sigbuf[16];
            ssize_t sn;
            while ((sn = read(s.sig_pipe[0], sigbuf, sizeof(sigbuf))) > 0) {
                shutdown = 1;
            }
            if (shutdown) break;

            /* editor commands (protocol mode) */
            if (s.opt.protocol)
                drain_commands(&s, &shutdown, &restart_requested);

            /* protocol: forward new history lines as run.output events */
            if (s.opt.protocol) {
                long long total = mz_output_total_lines(s.out);
                if (total > emitted_lines) {
                    const MzOutLine* items[64];
                    int hn = mz_output_history(s.out, items);
                    long long start = total - (total - emitted_lines);
                    /* visible window is the last hn lines */
                    long long skip = total - hn;
                    long long from = start < skip ? skip : start;
                    char ev[16384];
                    size_t ev_len = 0;
                    ev[0] = 0;
                    const char* sep = "";
                    for (long long i = from; i < total; i++) {
                        const MzOutLine* ln = items[(int)(i - (total - hn))];
                        char* esc = mz_diag_json_escape(ln->text ? ln->text : "");
                        int w = snprintf(ev + ev_len, sizeof(ev) - ev_len,
                                         "%s{\"stream\":\"%s\",\"data\":\"%s\"}",
                                         sep, ln->is_stderr ? "stderr" : "stdout",
                                         esc ? esc : "");
                        free(esc);
                        if (w < 0 || (size_t)w >= sizeof(ev) - ev_len) break;
                        ev_len += (size_t)w;
                        sep = ",";
                    }
                    if (ev_len) {
                        char composed[17600];
                        snprintf(composed, sizeof(composed),
                                 "\"run\":%lld,\"lines\":[%s]", generation, ev);
                        emit_event(&s, "run.output", composed);
                    }
                    emitted_lines = total;
                }
            }

            MzWatchEvent events[16];
            int ne = mz_watch_wait(s.watcher, 120, events, 16);
            if (ne > 0 && s.opt.watch) {
                /* report + coalesce the primary changed file */
                const char* primary = NULL;
                for (int i = 0; i < ne; i++) {
                    if (s.opt.protocol) {
                        char* escp = mz_diag_json_escape(events[i].path);
                        char extra[PATH_MAX + 96];
                        const char* kind =
                            events[i].kind == MZ_WATCH_MODIFIED ? "modified"
                            : events[i].kind == MZ_WATCH_CREATED ? "created"
                            : events[i].kind == MZ_WATCH_DELETED ? "deleted"
                                                                 : "renamed";
                        snprintf(extra, sizeof(extra),
                                 "\"kind\":\"%s\",\"path\":\"%s\"", kind,
                                 escp ? escp : events[i].path);
                        free(escp);
                        emit_event(&s, "watch.event", extra);
                    } else if (s.opt.verbose) {
                        const char* kind =
                            events[i].kind == MZ_WATCH_MODIFIED ? "File modified"
                            : events[i].kind == MZ_WATCH_CREATED ? "File created"
                            : events[i].kind == MZ_WATCH_DELETED ? "File deleted"
                                                                 : "File renamed";
                        tui_watcher_event(&s, err, kind);
                    }
                    if (!primary && mz_watch_source_file(events[i].path))
                        primary = events[i].path;
                }
                /* evaluate EVERY source-file event in the batch: a
                   delete+recreate pair arrives as two events for one
                   path and the recreated state must win (spec 4.7) */
                const char* accepted = NULL;
                for (int i = 0; i < ne && !accepted; i++) {
                    const char* cand = events[i].path;
                    if (!mz_watch_source_file(cand)) continue;
                    int dup = 0;
                    for (int j = 0; j < i; j++)
                        if (strcmp(events[j].path, cand) == 0) dup = 1;
                    if (dup) continue;
                    int stable = mz_reload_file_stable(cand, s.opt.stable_ms);
                    unsigned long long h = mz_reload_content_hash(cand);
                    if (stable && live_hash_changed(cand, h)) accepted = cand;
                }
                if (!accepted && primary) {
                    /* a missing file (delete event) may have stabilized
                       by now as a recreate: give it one stable window */
                    int stable = mz_reload_file_stable(primary, s.opt.stable_ms);
                    unsigned long long h = mz_reload_content_hash(primary);
                    if (stable && live_hash_changed(primary, h))
                        accepted = primary;
                }
                if (accepted) {
                    restart_requested = 1;
                    s.restarts++;
                    if (!s.opt.protocol)
                        fprintf(err, "  %s↻ restart %d (%s)%s\n",
                                C_CYAN(ui_allowed(&s)), s.restarts, accepted,
                                C_RESET(ui_allowed(&s)));
                    if (strcmp(accepted, s.path_abs) == 0)
                        live_show_diff(&s, err);
                }
            }

            if (mz_reload_poll(s.mgr, &info)) {
                child_done = 1;
                break;
            }
            if (restart_requested) {
                /* cancel the previous execution (spec 4.4-4.6) */
                mz_reload_stop(s.mgr, 700);
                mz_reload_wait(s.mgr, &info);
                child_done = 1;
            }
        }

        if (shutdown) break;

        /* ---- run finished ---- */
        /* give the pump threads a short grace to drain their final
           chunk (the child just exited; EOF arrives within a few ms) */
        {
            struct timespec grace = { 0, 60 * 1000 * 1000 };
            nanosleep(&grace, NULL);
        }
        pthread_mutex_lock(&s.lock);
        LiveStatus st = s.status;
        pthread_mutex_unlock(&s.lock);

        /* diagnostics capture */
        if (!s.is_mzx) {
            /* the child's stderr carried its diagnostics (text mode) or
               the full JSON document (--json in protocol mode); history
               has both; assemble stderr history for this run */
            const MzOutLine* hist[256];
            int hn = mz_output_history(s.out, hist);
            char* acc = NULL;
            size_t acc_len = 0, acc_cap = 0;
            for (int i = hn - 1; i >= 0; i--) {
                if (hist[i]->run != generation || !hist[i]->is_stderr) continue;
                size_t l = strlen(hist[i]->text);
                if (acc_len + l + 1 > acc_cap) {
                    acc_cap = (acc_len + l + 1) * 2;
                    char* na = (char*)realloc(acc, acc_cap);
                    if (!na) break;
                    acc = na;
                }
                /* prepend in reverse order */
                memmove(acc + l, acc, acc_len);
                memcpy(acc, hist[i]->text, l);
                acc_len += l;
                if (acc) acc[acc_len] = 0;
                if (acc_len > 512 * 1024) break;
            }
            if (acc) {
                DiagSet parsed;
                if (s.proto_child_json) diagset_parse_json(&parsed, acc);
                else diagset_parse_text(&parsed, acc);
                int unchanged = s.have_prev_diags && diagset_same(&parsed, &s.prev_diags);
                s.last_diags = parsed;
                s.prev_diags = parsed;
                s.have_prev_diags = 1;
                if (s.opt.protocol) {
                    char items_json[4096];
                    size_t ij = 0;
                    items_json[0] = 0;
                    const char* isep = "";
                    for (int i = 0; i < parsed.count; i++) {
                        char* ec = mz_diag_json_escape(parsed.items[i].code);
                        char* es = mz_diag_json_escape(parsed.items[i].severity);
                        char* ef = mz_diag_json_escape(parsed.items[i].file);
                        char* et = mz_diag_json_escape(parsed.items[i].title);
                        int w = snprintf(items_json + ij,
                                         sizeof(items_json) - ij,
                                         "%s{\"severity\":\"%s\",\"code\":\"%s\","
                                         "\"file\":\"%s\",\"line\":%d,\"column\":%d,"
                                         "\"title\":\"%s\"}",
                                         isep, es ? es : "", ec ? ec : "",
                                         ef ? ef : "", parsed.items[i].line,
                                         parsed.items[i].column,
                                         et ? et : "");
                        free(ec); free(es); free(ef); free(et);
                        if (w < 0 || (size_t)w >= sizeof(items_json) - ij) break;
                        ij += (size_t)w;
                        isep = ",";
                    }
                    char* escf = mz_diag_json_escape(s.path_abs);
                    char extra[PATH_MAX + 4600];
                    snprintf(extra, sizeof(extra),
                             "\"run\":%lld,\"file\":\"%s\",\"count\":%d,"
                             "\"items\":[%s]",
                             generation, escf ? escf : s.path_abs, parsed.count,
                             items_json);
                    free(escf);
                    emit_event(&s, "run.diagnostics", extra);
                }
                if (!s.opt.protocol && !s.opt.no_ui)
                    tui_diagnostics(&s, err, &parsed, unchanged);
            }
            free(acc);
        }

        if (s.opt.protocol) {
            char extra[256];
            snprintf(extra, sizeof(extra),
                     "\"run\":%lld,\"exit_code\":%d,\"duration_ms\":%lld,"
                     "\"state\":\"%s\"",
                     generation, info.exit_code,
                     info.ended_ms - info.started_ms,
                     st == LIVE_STATUS_EXITED ? "exited"
                     : st == LIVE_STATUS_FAILED ? "failed"
                     : st == LIVE_STATUS_CRASHED ? "crashed" : "canceled");
            emit_event(&s, "run.finished", extra);
        } else if (st != LIVE_STATUS_CANCELED) {
            if (s.opt.no_ui) {
                fprintf(err, "mozhi dev: %s (exit %d)\n", status_word(st),
                        info.exit_code);
            } else {
                tui_result_line(&s, err, &info);
                if (!s.opt.no_ui && s.have_prev_diags && s.last_diags.count == 0 &&
                    st == LIVE_STATUS_EXITED) {
                    /* diagnostics panel already said "No errors" */
                } else if (!s.opt.no_ui && !s.have_prev_diags) {
                    tui_diagnostics(&s, err, &s.last_diags, 0);
                }
            }
            if (st == LIVE_STATUS_FAILED || st == LIVE_STATUS_CRASHED)
                s.ever_failed = 1;
            exit_code = info.exit_code;
        }

        /* refresh the in-memory content of the executed version (the
           stored .last snapshot only moves at change-acceptance time) */
        if (!s.is_mzx) {
            char* cur = NULL;
            if (read_file_all(s.path_abs, &cur)) {
                if (s.last_content) free(s.last_content);
                s.last_content = cur;
            }
        }

        if (restart_requested) {
            restart_requested = 0;
            /* loop: spawn the next generation */
            continue;
        }

        /* natural completion: with watch enabled, keep watching */
        if (!s.opt.watch) break;
        if (!s.opt.protocol && !s.opt.no_ui) tui_footer(&s, err);
        else if (!s.opt.protocol && s.opt.no_ui)
            fprintf(err, "mozhi dev: watching for changes...\n");

        /* wait for the next change (watcher persists across failures) */
        for (;;) {
            char sigbuf[16];
            ssize_t sn;
            while ((sn = read(s.sig_pipe[0], sigbuf, sizeof(sigbuf))) > 0)
                shutdown = 1;
            if (shutdown) break;
            if (s.opt.protocol)
                drain_commands(&s, &shutdown, &restart_requested);
            MzWatchEvent events[16];
            int ne = mz_watch_wait(s.watcher, 200, events, 16);
            if (ne > 0) {
                /* evaluate every source-file event; recreated files
                   must win over their earlier delete event */
                const char* accepted = NULL;
                for (int i = 0; i < ne && !accepted; i++) {
                    const char* cand = events[i].path;
                    if (!mz_watch_source_file(cand)) continue;
                    int dup = 0;
                    for (int j = 0; j < i; j++)
                        if (strcmp(events[j].path, cand) == 0) dup = 1;
                    if (dup) continue;
                    int stable = mz_reload_file_stable(cand, s.opt.stable_ms);
                    unsigned long long h = mz_reload_content_hash(cand);
                    if (stable && live_hash_changed(cand, h)) accepted = cand;
                }
                if (accepted) {
                    restart_requested = 1;
                    s.restarts++;
                    if (!s.opt.protocol)
                        fprintf(err, "  %s↻ restart %d (%s)%s\n",
                                C_CYAN(ui_allowed(&s)), s.restarts, accepted,
                                C_RESET(ui_allowed(&s)));
                    if (strcmp(accepted, s.path_abs) == 0)
                        live_show_diff(&s, err);
                }
                if (restart_requested) break;
            }
        }
        if (shutdown) break;
    }

    /* ---- shutdown: safe teardown exactly once ---- */
    if (shutdown) exit_code = 130;
    mz_reload_stop(s.mgr, 800);
    mz_output_set_sink(s.out, NULL, NULL, 0);
    /* pumps exit when their pipes close (run teardown closed them) */
    if (s.opt.protocol) emit_event(&s, "live.stopped", NULL);
    else if (ui_allowed(&s))
        fprintf(err, "  %s● stopped%s\n", C_DIM(ui_allowed(&s)),
                C_RESET(ui_allowed(&s)));
    mz_output_pumps_stop(s.out);
    mz_output_free(s.out);
    mz_reload_free(s.mgr);
    mz_watch_free(s.watcher);
    free(s.last_content);
    if (s.sig_pipe[0] >= 0) close(s.sig_pipe[0]);
    if (s.sig_pipe[1] >= 0) close(s.sig_pipe[1]);
    g_sigpipe_w = -1;
    restore_signals();
    pthread_mutex_destroy(&s.lock);
    return exit_code;
}

/* ================= mz diff command ================= */

/* spawn git with argv (no shell), capture stdout. Returns malloc'd
 * buffer or NULL (git missing / error). */
static char* git_capture(char* const git_argv[], int* ok) {
    *ok = 0;
    int p[2];
    if (pipe(p) != 0) return NULL;
    pid_t pid = fork();
    if (pid < 0) {
        close(p[0]);
        close(p[1]);
        return NULL;
    }
    if (pid == 0) {
        dup2(p[1], STDOUT_FILENO);
        close(p[0]);
        close(p[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execvp(git_argv[0], (char* const*)git_argv);
        _exit(127);
    }
    close(p[1]);
    char* acc = NULL;
    size_t len = 0, cap = 0;
    char buf[8192];
    ssize_t n;
    while ((n = read(p[0], buf, sizeof(buf))) > 0) {
        if (len + (size_t)n + 1 > cap) {
            cap = (len + (size_t)n + 1) * 2;
            char* na = (char*)realloc(acc, cap);
            if (!na) break;
            acc = na;
        }
        memcpy(acc + len, buf, (size_t)n);
        len += (size_t)n;
    }
    close(p[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!acc) acc = (char*)calloc(1, 1);
    if (acc) acc[len] = 0;
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && acc && acc[0]) {
        *ok = 1;
        return acc;
    }
    free(acc);
    return NULL;
}

static int git_available(void) {
    char* const probe[] = { (char*)"git", (char*)"rev-parse", (char*)"--is-inside-work-tree", NULL };
    int ok = 0;
    char* out = git_capture(probe, &ok);
    int yes = ok && out && strncmp(out, "true", 4) == 0;
    free(out);
    return yes;
}

/* git HEAD content of a repo-relative path (malloc'd or NULL) */
static char* git_head_content(const char* abs_path) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", abs_path);
    char* slash = strrchr(dir, '/');
    if (!slash) return NULL;
    *slash = 0;
    char* fname = slash + 1;
    char* const argv1[] = { (char*)"git", (char*)"-C", dir, (char*)"ls-files",
                            fname, NULL };
    int ok = 0;
    char* tracked = git_capture(argv1, &ok);
    if (!tracked) return NULL;
    size_t tl = strlen(tracked);
    while (tl && (tracked[tl - 1] == '\n' || tracked[tl - 1] == '\r'))
        tracked[--tl] = 0;
    if (!tl) { free(tracked); return NULL; }
    char rev[PATH_MAX + 16];
    snprintf(rev, sizeof(rev), "HEAD:%s", tracked);
    char* const argv2[] = { (char*)"git", (char*)"-C", dir, (char*)"show",
                            rev, NULL };
    char* content = git_capture(argv2, &ok);
    free(tracked);
    return content;
}

static void print_stat_line(const char* label, const MzDiff* d, FILE* out) {
    fprintf(out, " %-*s | %d +, %d -\n", 32, label, d->added, d->removed);
}

int mz_live_diff_cmd(int argc, char** argv, int color_flag) {
    const char* file = NULL;
    const char* base = NULL;
    int live_only = 0, want_git = 0, stat_only = 0;
    int color = color_flag;
    if (color < 0) color = isatty(STDOUT_FILENO) ? 1 : 0;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--live") == 0) live_only = 1;
        else if (strcmp(argv[i], "--git") == 0) want_git = 1;
        else if (strcmp(argv[i], "--stat") == 0) stat_only = 1;
        else if (strcmp(argv[i], "--color") == 0) color = 1;
        else if (strcmp(argv[i], "--no-color") == 0) color = 0;
        else if (strcmp(argv[i], "--base") == 0 && i + 1 < argc) {
            base = argv[++i];
        } else if (argv[i][0] != '-' && !file) {
            file = argv[i];
        } else {
            fprintf(stderr, "mozhi diff: unknown option '%s'\n", argv[i]);
            fprintf(stderr, "usage: mz diff [file] [--live] [--git] [--stat] "
                            "[--base FILE] [--color|--no-color]\n");
            return 1;
        }
    }

    FILE* out = stdout;

    /* no file: git working-tree diff of modified .mz files */
    if (!file) {
        if (live_only) {
            fprintf(stderr, "mozhi diff: --live needs a file argument\n");
            return 1;
        }
        if (!git_available()) {
            fprintf(stderr,
                    "mozhi diff: not inside a git repository; "
                    "use 'mz diff <file.mz>' for the last-run diff\n");
            return 1;
        }
        char* const argv_status[] = { (char*)"git", (char*)"status", (char*)"--porcelain",
                                      NULL };
        int ok = 0;
        char* status = git_capture(argv_status, &ok);
        if (!status) {
            fprintf(stderr, "mozhi diff: git status failed\n");
            return 1;
        }
        int total_added = 0, total_removed = 0, files = 0;
        char* p = status;
        while (p && *p && files < 20) {
            char* eol = strchr(p, '\n');
            if (!eol) break;
            size_t linelen = (size_t)(eol - p);
            if (linelen < 4) { p = eol + 1; continue; }
            char line[PATH_MAX + 8];
            size_t take = linelen < sizeof(line) - 1 ? linelen : sizeof(line) - 1;
            memcpy(line, p, take);
            line[take] = 0;
            char* path = line + 3;
            /* rename entries: "R  old -> new" */
            char* arrow = strstr(path, " -> ");
            if (arrow) path = arrow + 4;
            if (!ends_with(path, ".mz")) { p = eol + 1; continue; }
            struct stat st;
            if (stat(path, &st) != 0) { p = eol + 1; continue; }
            char abs[PATH_MAX];
            if (!realpath(path, abs)) { p = eol + 1; continue; }
            char* head = git_head_content(abs);
            char* cur = NULL;
            if (!read_file_all(abs, &cur)) { free(head); p = eol + 1; continue; }
            MzDiff d;
            if (mz_diff_compute(head, cur, &d) == 0) {
                files++;
                total_added += d.added;
                total_removed += d.removed;
                if (stat_only) print_stat_line(path, &d, out);
                else {
                    fprintf(out, "%s%s%s\n", C_BOLD(color), path, C_RESET(color));
                    mz_diff_render(out, &d, color, 2, 200);
                    fprintf(out, "\n");
                }
                mz_diff_free(&d);
            }
            free(head);
            free(cur);
            p = eol + 1;
        }
        free(status);
        fprintf(out, " %d file(s) changed, %d insertions(+), %d deletions(-)\n",
                files, total_added, total_removed);
        return 0;
    }

    /* single file diff */
    char abs[PATH_MAX];
    if (!realpath(file, abs)) {
        fprintf(stderr, "mozhi diff: cannot open '%s'\n", file);
        return 1;
    }

    char* old_text = NULL;
    char base_label[PATH_MAX + 32];

    if (base) {
        old_text = NULL;
        if (!read_file_all(base, &old_text)) {
            fprintf(stderr, "mozhi diff: cannot read base '%s'\n", base);
            return 1;
        }
        snprintf(base_label, sizeof(base_label), "%s (base)", base);
    } else if (!want_git) {
        old_text = mz_live_snapshot_load(abs);
        if (old_text) snprintf(base_label, sizeof(base_label), "last live run");
    }
    if (!old_text && git_available()) {
        old_text = git_head_content(abs);
        if (old_text) snprintf(base_label, sizeof(base_label), "git HEAD");
    }
    if (!old_text) {
        old_text = (char*)calloc(1, 1);
        snprintf(base_label, sizeof(base_label), "(no previous version)");
    }

    char* cur = NULL;
    if (!read_file_all(abs, &cur)) {
        fprintf(stderr, "mozhi diff: cannot read '%s'\n", file);
        free(old_text);
        return 1;
    }

    MzDiff d;
    int rc = mz_diff_compute(old_text, cur, &d);
    free(old_text);
    free(cur);
    if (rc != 0) {
        fprintf(stderr, "mozhi diff: out of memory\n");
        return 1;
    }
    if (!stat_only)
        fprintf(out, "%s%s%s  %svs %s%s\n", C_BOLD(color), file, C_RESET(color),
                C_DIM(color), base_label, C_RESET(color));
    if (stat_only) print_stat_line(file, &d, out);
    else mz_diff_render(out, &d, color, 2, -1);
    mz_diff_free(&d);
    return 0;
}
