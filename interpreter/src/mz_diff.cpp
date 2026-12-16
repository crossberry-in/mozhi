/*
 * mz_diff.cpp — line-based diff: Myers O(ND) greedy algorithm with a
 * bounded edit-distance trace (D <= MZ_DIFF_MAX_D, ~2 MB), prefix and
 * suffix trimming, modified-block detection, stat counters and colored
 * rendering. Inputs beyond the bound degrade to a coarse replace-block
 * report instead of consuming unbounded memory.
 */
#include "mz_diff.h"

#include <stdlib.h>
#include <string.h>

#define MZ_DIFF_MAX_D 512

/* ---------------- input handling ---------------- */

char* mz_diff_read_file(const char* path, long* out_len) {
    if (!path || strcmp(path, "-") == 0) { /* "-" or NULL = empty text */
        if (out_len) *out_len = 0;
        char* e = (char*)malloc(1);
        if (e) e[0] = 0;
        return e;
    }
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;
    if (out_len) *out_len = (long)rd;
    return buf;
}

/* split text into malloc'd lines (no trailing '\n'); "" -> 0 lines */
static char** split_lines(const char* text, int* out_n) {
    int cap = 64, n = 0;
    char** lines = (char**)malloc((size_t)cap * sizeof(char*));
    if (!lines) { *out_n = 0; return NULL; }
    if (text) {
        const char* p = text;
        while (*p) {
            const char* nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            if (len && p[len - 1] == '\r') len--;
            if (n == cap) {
                cap *= 2;
                char** grown = (char**)realloc(lines, (size_t)cap * sizeof(char*));
                if (!grown) goto oom;
                lines = grown;
            }
            lines[n] = (char*)malloc(len + 1);
            if (!lines[n]) goto oom;
            memcpy(lines[n], p, len);
            lines[n][len] = 0;
            n++;
            if (!nl) break;
            p = nl + 1;
        }
    }
    *out_n = n;
    return lines;
oom:
    for (int i = 0; i < n; i++) free(lines[i]);
    free(lines);
    *out_n = 0;
    return NULL;
}

static void free_lines(char** lines, int n) {
    if (!lines) return;
    for (int i = 0; i < n; i++) free(lines[i]);
    free(lines);
}

/* deterministic 64-bit FNV-1a hash; equality is verified with strcmp
 * during the walk, so collisions cannot corrupt output */
static unsigned long long line_hash(const char* s) {
    unsigned long long h = 1469598103934665603ULL;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        h ^= (unsigned long long)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

/* ---------------- Myers core ---------------- */

struct DiffCtx {
    char* const* a;      /* old core lines (post prefix trim)  */
    char* const* b;      /* new core lines (post prefix trim)  */
    unsigned long long* ha;
    unsigned long long* hb;
    int n, m;
};

/* trace rows: trace[d * STRIDE + (k + MZ_DIFF_MAX_D)] = furthest x */
#define MZ_DIFF_STRIDE (2 * MZ_DIFF_MAX_D + 1)

static int myers_trace(const DiffCtx* c, int* trace, int* out_d) {
    int* v = (int*)calloc(MZ_DIFF_STRIDE + 2, sizeof(int));
    if (!v) return -1;
    int found = -1;
    for (int d = 0; d <= MZ_DIFF_MAX_D; d++) {
        for (int k = -d; k <= d; k += 2) {
            int idx = k + MZ_DIFF_MAX_D;
            int x;
            if (k == -d || (k != d && v[idx - 1] < v[idx + 1]))
                x = v[idx + 1];          /* down: insert from b */
            else
                x = v[idx - 1] + 1;      /* right: delete from a */
            int y = x - k;
            while (x < c->n && y < c->m && c->ha[x] == c->hb[y] &&
                   strcmp(c->a[x], c->b[y]) == 0) {
                x++;
                y++;
            }
            v[idx] = x;
            trace[d * MZ_DIFF_STRIDE + idx] = x;
            if (x >= c->n && y >= c->m) { found = d; break; }
        }
        if (found >= 0) break;
    }
    free(v);
    if (found < 0) return -2; /* edit distance beyond bound */
    *out_d = found;
    return 0;
}

struct Edit { char type; int ai; int bi; }; /* 'd': old line ai; 'i': new line bi; '=': both */

static int backtrace(const DiffCtx* c, const int* trace, int d,
                     struct Edit** out, int* out_n) {
    int max_edits = d + c->n + c->m + 1;
    struct Edit* edits =
        (struct Edit*)malloc((size_t)max_edits * sizeof(struct Edit));
    if (!edits) return -1;
    int ne = 0;
    int x = c->n, y = c->m;
    for (int dd = d; dd >= 1; dd--) {
        const int* row = &trace[dd * MZ_DIFF_STRIDE];
        const int* prev_row = &trace[(dd - 1) * MZ_DIFF_STRIDE];
        int k = x - y;
        int idx = k + MZ_DIFF_MAX_D;
        int prev_k;
        if (k == -dd || (k != dd && row[idx - 1] < row[idx + 1])) prev_k = k + 1;
        else prev_k = k - 1;
        int prev_x = prev_row[prev_k + MZ_DIFF_MAX_D];
        int prev_y = prev_x - prev_k;
        /* snake between (prev_x, prev_y) and (x, y) */
        while (x > prev_x && y > prev_y) {
            x--;
            y--;
            edits[ne].type = '=';
            edits[ne].ai = x;
            edits[ne].bi = y;
            ne++;
        }
        if (x == prev_x) {          /* down: insert b[prev_y] */
            y--;
            edits[ne].type = 'i';
            edits[ne].ai = -1;
            edits[ne].bi = y;
            ne++;
        } else {                    /* right: delete a[prev_x] */
            x--;
            edits[ne].type = 'd';
            edits[ne].ai = x;
            edits[ne].bi = -1;
            ne++;
        }
    }
    /* the d=0 row: everything left is the initial snake */
    while (x > 0 && y > 0) {
        x--;
        y--;
        edits[ne].type = '=';
        edits[ne].ai = x;
        edits[ne].bi = y;
        ne++;
    }
    while (x > 0) {
        x--;
        edits[ne].type = 'd';
        edits[ne].ai = x;
        edits[ne].bi = -1;
        ne++;
    }
    while (y > 0) {
        y--;
        edits[ne].type = 'i';
        edits[ne].ai = -1;
        edits[ne].bi = y;
        ne++;
    }
    for (int i = 0; i < ne / 2; i++) {
        struct Edit t = edits[i];
        edits[i] = edits[ne - 1 - i];
        edits[ne - 1 - i] = t;
    }
    *out = edits;
    *out_n = ne;
    return 0;
}

/* ---------------- result assembly ---------------- */

/* mark remove+add runs of comparable size as modified pairs */
static void mark_modified(MzDiff* d) {
    int i = 0;
    while (i < d->count) {
        if (d->items[i].op == MZ_DIFF_DEL) {
            int j = i;
            while (j < d->count && d->items[j].op == MZ_DIFF_DEL) j++;
            int k = j;
            while (k < d->count && d->items[k].op == MZ_DIFF_ADD) k++;
            int ndel = j - i, nadd = k - j;
            if (nadd > 0 && ndel > 0 &&
                (ndel == nadd || (ndel <= nadd * 2 && nadd <= ndel * 2))) {
                for (int t = i; t < k; t++) d->items[t].modified = 1;
                d->modified_blocks++;
            }
            i = k;
        } else {
            i++;
        }
    }
}

int mz_diff_compute(const char* old_text, const char* new_text, MzDiff* out) {
    memset(out, 0, sizeof(*out));
    int na = 0, nb = 0;
    char** a = split_lines(old_text ? old_text : "", &na);
    char** b = split_lines(new_text ? new_text : "", &nb);
    if (!a || !b) {
        free_lines(a, na);
        free_lines(b, nb);
        return -1;
    }

    int pre = 0;
    while (pre < na && pre < nb && strcmp(a[pre], b[pre]) == 0) pre++;
    int suf = 0;
    while (suf < na - pre && suf < nb - pre &&
           strcmp(a[na - 1 - suf], b[nb - 1 - suf]) == 0) suf++;
    int ca = na - pre - suf;
    int cb = nb - pre - suf;

    /* entry allocation bound: prefix + suffix + worst-case edits */
    int failed = 0;
    int coarse = 0;
    if (ca + cb > MZ_DIFF_MAX_LINES) coarse = 1;

    int ne = 0;
    struct Edit* edits = NULL;
    int* trace = NULL;

    if (coarse) {
        ne = 2;
    } else if (ca == 0 && cb == 0) {
        ne = 0;
    } else if (ca == 0 || cb == 0) {
        ne = ca + cb;
        edits = (struct Edit*)malloc((size_t)ne * sizeof(struct Edit));
        if (!edits) failed = 1;
        else {
            int t = 0;
            for (int i = 0; i < ca; i++) {
                edits[t].type = 'd'; edits[t].ai = i; edits[t].bi = -1; t++;
            }
            for (int j = 0; j < cb; j++) {
                edits[t].type = 'i'; edits[t].ai = -1; edits[t].bi = j; t++;
            }
        }
    } else {
        trace = (int*)malloc(((size_t)MZ_DIFF_MAX_D + 1) * MZ_DIFF_STRIDE *
                             sizeof(int));
        if (!trace) failed = 1;
        else {
            memset(trace, 0, ((size_t)MZ_DIFF_MAX_D + 1) * MZ_DIFF_STRIDE *
                   sizeof(int));
            struct DiffCtx ctx;
            ctx.a = a + pre;
            ctx.b = b + pre;
            ctx.n = ca;
            ctx.m = cb;
            ctx.ha = (unsigned long long*)malloc((size_t)ca * sizeof(unsigned long long));
            ctx.hb = (unsigned long long*)malloc((size_t)cb * sizeof(unsigned long long));
            if (!ctx.ha || !ctx.hb) failed = 1;
            else {
                for (int i = 0; i < ca; i++) ctx.ha[i] = line_hash(a[pre + i]);
                for (int j = 0; j < cb; j++) ctx.hb[j] = line_hash(b[pre + j]);
                int d = 0;
                int rc = myers_trace(&ctx, trace, &d);
                if (rc == -1) failed = 1;
                else if (rc == -2) { coarse = 1; ne = 2; }
                else if (backtrace(&ctx, trace, d, &edits, &ne) != 0) failed = 1;
            }
            free(ctx.ha);
            free(ctx.hb);
        }
    }

    int w = 0;
    if (!failed) {
        int total = pre + suf + ne;
        out->items =
            (MzDiffEntry*)malloc((size_t)(total > 0 ? total : 1) * sizeof(MzDiffEntry));
        if (!out->items) failed = 1;
        else {
            for (int i = 0; i < pre; i++) {
                MzDiffEntry* e = &out->items[w++];
                memset(e, 0, sizeof(*e));
                e->op = MZ_DIFF_EQUAL;
                e->line_old = i + 1;
                e->line_new = i + 1;
                e->text = strdup(a[i]);
            }
            if (coarse) {
                MzDiffEntry* e = &out->items[w++];
                memset(e, 0, sizeof(*e));
                e->op = MZ_DIFF_DEL;
                e->line_old = pre + 1;
                e->text = (char*)malloc(64);
                snprintf(e->text, 64, "[%d lines removed]", ca);
                out->removed += ca;
                e = &out->items[w++];
                memset(e, 0, sizeof(*e));
                e->op = MZ_DIFF_ADD;
                e->line_new = pre + 1;
                e->text = (char*)malloc(64);
                snprintf(e->text, 64, "[%d lines added]", cb);
                out->added += cb;
            } else {
                for (int i = 0; i < ne; i++) {
                    MzDiffEntry* e = &out->items[w++];
                    memset(e, 0, sizeof(*e));
                    if (edits[i].type == '=') {
                        e->op = MZ_DIFF_EQUAL;
                        e->line_old = pre + edits[i].ai + 1;
                        e->line_new = pre + edits[i].bi + 1;
                        e->text = strdup(a[pre + edits[i].ai]);
                    } else if (edits[i].type == 'd') {
                        e->op = MZ_DIFF_DEL;
                        e->line_old = pre + edits[i].ai + 1;
                        e->text = strdup(a[pre + edits[i].ai]);
                        out->removed++;
                    } else {
                        e->op = MZ_DIFF_ADD;
                        e->line_new = pre + edits[i].bi + 1;
                        e->text = strdup(b[pre + edits[i].bi]);
                        out->added++;
                    }
                }
            }
            for (int i = 0; i < suf; i++) {
                MzDiffEntry* e = &out->items[w++];
                memset(e, 0, sizeof(*e));
                e->op = MZ_DIFF_EQUAL;
                e->line_old = na - suf + i + 1;
                e->line_new = nb - suf + i + 1;
                e->text = strdup(a[na - suf + i]);
            }
            out->count = w;
            out->truncated = coarse;
            mark_modified(out);
        }
    }

    free(edits);
    free(trace);
    free_lines(a, na);
    free_lines(b, nb);
    if (failed) {
        mz_diff_free(out);
        return -1;
    }
    return 0;
}

void mz_diff_free(MzDiff* d) {
    if (!d || !d->items) return;
    for (int i = 0; i < d->count; i++) free(d->items[i].text);
    free(d->items);
    memset(d, 0, sizeof(*d));
}

void mz_diff_render(FILE* out, const MzDiff* d, int color,
                    int context, int max_output) {
    if (!out || !d) return;
    const char* GREEN  = color ? "\033[32m" : "";
    const char* RED    = color ? "\033[31m" : "";
    const char* YELLOW = color ? "\033[33m" : "";
    const char* GRAY   = color ? "\033[90m" : "";
    const char* BOLD   = color ? "\033[1m" : "";
    const char* RESET  = color ? "\033[0m" : "";

    int n = d->count;
    char* show = (char*)calloc(n > 0 ? (size_t)n : 1, 1);
    if (!show) return;
    int any_change = 0;
    for (int i = 0; i < n; i++) {
        if (d->items[i].op != MZ_DIFF_EQUAL) {
            any_change = 1;
            for (int t = i - context; t <= i + context; t++)
                if (t >= 0 && t < n) show[t] = 1;
        }
    }
    if (!any_change) {
        fprintf(out, "%s(no changes)%s\n", GRAY, RESET);
        free(show);
        return;
    }
    int emitted = 0;
    int in_gap = 0;
    for (int i = 0; i < n; i++) {
        if (max_output >= 0 && emitted >= max_output) {
            fprintf(out, "%s(diff output truncated at %d lines)%s\n",
                    GRAY, max_output, RESET);
            break;
        }
        const MzDiffEntry* e = &d->items[i];
        if (!show[i]) {
            if (!in_gap) {
                fprintf(out, "%s  ...\n%s", GRAY, RESET);
                in_gap = 1;
                emitted++;
            }
            continue;
        }
        in_gap = 0;
        if (e->modified && (i == 0 || !d->items[i - 1].modified)) {
            fprintf(out, "%s  ~ modified%s\n", YELLOW, RESET);
            emitted++;
        }
        if (e->op == MZ_DIFF_DEL) {
            fprintf(out, "%s-%-5d %s%s\n", RED, e->line_old, e->text, RESET);
        } else if (e->op == MZ_DIFF_ADD) {
            fprintf(out, "%s+     %s%s\n", GREEN, e->text, RESET);
        } else {
            fprintf(out, "%s %d   %s%s\n", GRAY, e->line_old, e->text, RESET);
        }
        emitted++;
    }
    fprintf(out, "%s%d file line(s) added, %d removed%s\n",
            BOLD, d->added, d->removed, RESET);
    free(show);
}

int mz_diff_files(const char* old_path, const char* new_path, MzDiff* out) {
    char* a = mz_diff_read_file(old_path, NULL);
    char* b = mz_diff_read_file(new_path, NULL);
    if (!a || !b) {
        free(a);
        free(b);
        memset(out, 0, sizeof(*out));
        return -1;
    }
    int rc = mz_diff_compute(a, b, out);
    free(a);
    free(b);
    return rc;
}
