/*
 * mz_diag_render.cpp — Terminal (text) and JSON renderers for the
 * central diagnostics engine (see include/mz_diag.h).
 *
 * Text output shape (ANSI colors when enabled):
 *
 *   error[LEX001]: illegal character in source
 *     --> app.mz:1:14
 *    1 | echo(string(5 ^ 3))
 *      |              ^
 *      |
 *   reason: the character '^' is not part of the Mozhi language
 *   help:   exponentiation is written with '**', e.g. '5 ** 3'
 *   docs:   https://crossberry-in.github.io/mozhi-doc/errors/LEX001
 *
 * Coordinates: lines and columns are 1-based; a column counts one
 * Unicode code point; a tab counts as one column. Rendering expands
 * tabs to 4-space stops so the caret stays visually aligned.
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#endif
#include "mz_diag.h"
#include "mz_errors.h"

#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define GUTTER_BUF 12

/* ================= UTF-8 helpers ================= */

static int utf8_decode(const unsigned char* s, int len, unsigned* out_cp) {
    if (len <= 0) { *out_cp = 0; return 0; }
    unsigned char c = s[0];
    if (c < 0x80) { *out_cp = c; return 1; }
    int n = 0; unsigned cp = 0;
    if ((c & 0xE0) == 0xC0) { n = 2; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { n = 3; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { n = 4; cp = c & 0x07; }
    else { *out_cp = c; return 1; }
    if (n > len) { *out_cp = c; return 1; }
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *out_cp = c; return 1; }
        cp = (cp << 6) | (unsigned)(s[i] & 0x3F);
    }
    *out_cp = cp;
    return n;
}

static int cp_is_wide(unsigned cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6);
}

/* Display width in terminal cells: tab -> next multiple of 4,
 * wide code point -> 2 cells, anything else -> 1 cell. */
static int display_width(const char* src, int len) {
    int w = 0, i = 0;
    const unsigned char* p = (const unsigned char*)src;
    while (i < len) {
        unsigned cp;
        int n = utf8_decode(p + i, len - i, &cp);
        if (n <= 0) break;
        if (cp == '\t') w += 4 - (w % 4);
        else if (cp_is_wide(cp)) w += 2;
        else w += 1;
        i += n;
    }
    return w;
}

/* ================= source line access ================= */

typedef struct {
    const char* start;
    int len;
} SrcLine;

static int find_line(const char* src, int lineno, SrcLine* out) {
    if (!src || lineno < 1) return 0;
    const char* p = src;
    int cur = 1;
    while (p && *p) {
        const char* eol = strchr(p, '\n');
        int len = eol ? (int)(eol - p) : (int)strlen(p);
        if (len > 0 && p[len - 1] == '\r') len--;
        if (cur == lineno) { out->start = p; out->len = len; return 1; }
        if (!eol) break;
        p = eol + 1;
        cur++;
    }
    return 0;
}

/* display cells before source column `col` (1-based) inside line */
static int cells_before_column(const char* line, int len, int col) {
    const unsigned char* p = (const unsigned char*)line;
    int i = 0, cur = 1, w = 0;
    while (i < len && cur < col) {
        unsigned cp; int n = utf8_decode(p + i, len - i, &cp);
        if (n <= 0) break;
        w += (cp == '\t') ? 4 - (w % 4) : (cp_is_wide(cp) ? 2 : 1);
        i += n; cur++;
    }
    return w;
}

/* ================= color ================= */

typedef struct {
    int on;
    const char* err;
    const char* warn;
    const char* info;
    const char* hint;
    const char* dim;
    const char* bold;
    const char* uline;
    const char* reset;
} Palette;

static void palette_init(Palette* p, int on) {
    p->on = on;
    p->err = "\x1b[1;31m"; p->warn = "\x1b[1;33m"; p->info = "\x1b[1;36m";
    p->hint = "\x1b[1;35m"; p->dim = "\x1b[2m"; p->bold = "\x1b[1m";
    p->uline = "\x1b[4m"; p->reset = "\x1b[0m";
    if (!on) {
        p->err = p->warn = p->info = p->hint = "";
        p->dim = p->bold = p->uline = p->reset = "";
    }
}

static const char* sev_color(const Palette* p, MZSeverity sev) {
    switch (sev) {
        case MZ_SEV_ERROR:   return p->err;
        case MZ_SEV_WARNING: return p->warn;
        case MZ_SEV_INFO:    return p->info;
        case MZ_SEV_HINT:    return p->hint;
        case MZ_SEV_DEBUG:   return p->info;   /* debug renders like info */
        case MZ_SEV_TRACE:   return p->dim;    /* trace renders dim       */
    }
    return p->err;
}

/* ================= text renderer ================= */

static void render_snippet(FILE* out, const MZDiagnostics* d, const MZDiagnostic* it,
                           const Palette* pal) {
    SrcLine sl;
    if (!find_line(d->source, it->line, &sl)) {
        /* no source (e.g. REPL line already freed): render position only */
        fprintf(out, "%s   |%s\n", pal->dim, pal->reset);
        return;
    }

    char lno[GUTTER_BUF];
    snprintf(lno, sizeof(lno), "%d", it->line);
    int gutter = (int)strlen(lno);

    const char* line_s = sl.start;
    int line_len = sl.len;
    int span_cell = it->column > 1 ? cells_before_column(line_s, line_len, it->column) : 0;

    int width = d->width > 20 ? d->width : 100;
    int budget = width - gutter - 6;
    if (budget < 20) budget = 20;

    int trunc_head = 0, trunc_tail = 0;
    int total_w = display_width(line_s, line_len);
    if (total_w > budget) {
        int win = budget - 3;
        int start_cell = span_cell - win / 3;
        if (start_cell < 0) start_cell = 0;
        if (total_w - win > 0 && start_cell > total_w - win) start_cell = total_w - win;
        trunc_head = start_cell;
        trunc_tail = total_w - (start_cell + win);
        if (trunc_tail < 0) trunc_tail = 0;
        /* byte offsets for the window */
        const unsigned char* p = (const unsigned char*)line_s;
        int w = 0, i = 0, head_end = 0, tail_start = line_len;
        while (i < line_len) {
            unsigned cp; int n = utf8_decode(p + i, line_len - i, &cp);
            if (n <= 0) break;
            if (w == start_cell) head_end = i;
            if (w == start_cell + win) { tail_start = i; break; }
            w += (cp == '\t') ? 4 - (w % 4) : (cp_is_wide(cp) ? 2 : 1);
            i += n;
        }
        line_s += head_end;
        line_len = tail_start - head_end;
        if (line_len < 0) line_len = 0;
        span_cell -= trunc_head;
        if (span_cell < 0) span_cell = 0;
    }

    /* source line */
    {
        char* buf = static_cast<char*>(malloc((size_t)line_len + 1));
        memcpy(buf, line_s, (size_t)line_len);
        buf[line_len] = 0;
        /* render tabs expanded so the caret row matches */
        fprintf(out, "%s%s |%s ", pal->dim, lno, pal->reset);
        if (trunc_head > 0) fputs("...", out);
        for (const unsigned char* p = (const unsigned char*)buf; *p; p++) {
            if (*p == '\t') { for (int k = 0; k < 4; k++) fputc(' ', out); }
            else fputc(*p, out);
        }
        if (trunc_tail > 0) fputs("...", out);
        fprintf(out, "\n");
        free(buf);
    }

    /* caret row */
    {
        int lead = span_cell + (trunc_head > 0 ? 3 : 0);
        if (lead < 0) lead = 0;
        int span_cells = 1;
        if (it->end_column >= it->column && it->end_line == it->line)
            span_cells = it->end_column - it->column + 1;
        if (span_cells < 1) span_cells = 1;
        if (span_cells > budget - lead) span_cells = budget - lead > 1 ? budget - lead : 1;
        fprintf(out, "%s%*s |%s ", pal->dim, gutter, "", pal->reset);
        if (lead > 0) fprintf(out, "%*s", lead, "");
        fprintf(out, "%s", sev_color(pal, it->severity));
        for (int i = 0; i < span_cells; i++) fputc('^', out);
        fprintf(out, "%s\n", pal->reset);
    }

    fprintf(out, "%s%*s |%s\n", pal->dim, gutter, "", pal->reset);
}

static void render_one_text(FILE* out, const MZDiagnostics* d, const MZDiagnostic* it,
                            const Palette* pal) {
    const char* sc = sev_color(pal, it->severity);
    fprintf(out, "%s%s[%s]%s: %s%s%s\n",
            sc, mz_severity_label(it->severity), it->code, pal->reset,
            pal->bold, it->title, pal->reset);

    if (it->line > 0) {
        fprintf(out, "%s  --> %s:%d:%d%s\n",
                pal->dim, it->file[0] ? it->file : "<input>",
                it->line, it->column > 0 ? it->column : 1, pal->reset);
        render_snippet(out, d, it, pal);
    } else {
        fprintf(out, "%s  --> %s%s\n", pal->dim,
                it->file[0] ? it->file : "<input>", pal->reset);
    }

    if (it->reason[0])
        fprintf(out, "%sreason:%s %s\n", pal->dim, pal->reset, it->reason);
    if (it->help[0])
        fprintf(out, "%shelp:  %s%s\n", sc, pal->reset, it->help);
    if (it->related_count > 0) {
        fprintf(out, "%snotes:%s %d related diagnostic(s) grouped here:",
                pal->dim, pal->reset, it->related_count);
        for (int r = 0; r < it->related_count; r++)
            fprintf(out, " %s", it->related[r]);
        fputc('\n', out);
    }
    {
        char url[512];
        fprintf(out, "%sdocs:  %s%s%s%s\n",
                pal->dim, pal->uline,
                mz_diag_docs_url(it->code, url, sizeof(url)), pal->reset, pal->dim ? "" : "");
    }
    fputc('\n', out);
}

/* ================= JSON renderer ================= */

char* mz_diag_json_escape(const char* s) {
    if (!s) s = "";
    size_t cap = strlen(s) * 6 + 8;
    char* out = static_cast<char*>(malloc(cap));
    if (!out) return NULL;
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        unsigned char c = *p;
        const char* esc = NULL;
        switch (c) {
            case '"':  esc = "\\\""; break;
            case '\\': esc = "\\\\"; break;
            case '\n': esc = "\\n";  break;
            case '\r': esc = "\\r";  break;
            case '\t': esc = "\\t";  break;
            case '\b': esc = "\\b";  break;
            case '\f': esc = "\\f";  break;
        }
        if (esc) {
            size_t l = strlen(esc);
            memcpy(out + o, esc, l);
            o += l;
        } else if (c < 0x20) {
            o += (size_t)snprintf(out + o, cap - o, "\\u%04x", c);
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = 0;
    return out;
}

static void json_str(FILE* out, const char* s) {
    char* e = mz_diag_json_escape(s);
    fputs(e, out);
    free(e);
}

static void render_one_json(FILE* out, const MZDiagnostic* it) {
    char url[512];
    mz_diag_docs_url(it->code, url, sizeof(url));
    fputs("    {\n", out);
    if (it->error_id[0]) {
        fprintf(out, "      \"errorId\": \""); json_str(out, it->error_id); fputs("\",\n", out);
    }
    fprintf(out, "      \"code\": \""); json_str(out, it->code); fputs("\",\n", out);
    {
        /* unified code from the Error Intelligence Engine registry */
        const char* uni = mz_errors_unified(it->code);
        if (uni) {
            fprintf(out, "      \"unifiedCode\": \""); json_str(out, uni); fputs("\",\n", out);
        }
    }
    fprintf(out, "      \"severity\": \"%s\",\n", mz_severity_name(it->severity));
    fprintf(out, "      \"category\": \"%s\",\n", mz_category_name(it->category));
    fputs("      \"message\": \"", out); json_str(out, it->title); fputs("\",\n", out);
    fputs("      \"reason\": \"", out); json_str(out, it->reason); fputs("\",\n", out);
    fputs("      \"help\": \"", out); json_str(out, it->help); fputs("\",\n", out);
    fprintf(out, "      \"file\": \""); json_str(out, it->file); fputs("\",\n", out);
    fprintf(out, "      \"line\": %d,\n", it->line);
    fprintf(out, "      \"column\": %d,\n", it->column > 0 ? it->column : 1);
    fprintf(out, "      \"endLine\": %d,\n", it->end_line > 0 ? it->end_line : it->line);
    fprintf(out, "      \"endColumn\": %d,\n", it->end_column > 0 ? it->end_column : it->column);
    fprintf(out, "      \"documentation\": \"%s\",\n", url);
    fprintf(out, "      \"suppressed\": %s,\n", it->suppressed ? "true" : "false");
    fputs("      \"related\": [", out);
    for (int r = 0; r < it->related_count; r++) {
        if (r) fputs(", ", out);
        fprintf(out, "\"%s\"", it->related[r]);
    }
    fputs("]\n", out);
    fputs("    }", out);
}

void mz_diag_render_json(const MZDiagnostics* d, FILE* out) {
    fputs("{\n", out);
    fprintf(out, "  \"schema\": \"%s\",\n", mz_diag_json_schema());
    fprintf(out, "  \"file\": \"");
    json_str(out, d->file ? d->file : "<input>");
    fputs("\",\n", out);
    fputs("  \"diagnostics\": [\n", out);
    int first = 1;
    for (int i = 0; i < d->count; i++) {
        if (!first) fputs(",\n", out);
        first = 0;
        render_one_json(out, &d->items[i]);
    }
    fputs("\n  ],\n", out);
    int e = 0, w = 0, inf = 0, h = 0, sup = 0;
    for (int i = 0; i < d->count; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->suppressed) { sup++; continue; }
        switch (it->severity) {
            case MZ_SEV_ERROR: e++; break;
            case MZ_SEV_WARNING: w++; break;
            case MZ_SEV_INFO: inf++; break;
            case MZ_SEV_HINT: h++; break;
        }
    }
    fprintf(out,
            "  \"summary\": {\"errors\": %d, \"warnings\": %d, \"info\": %d, "
            "\"hints\": %d, \"suppressed\": %d}\n",
            e, w, inf, h, sup);
    fputs("}\n", out);
}

void mz_diag_render(const MZDiagnostics* d, FILE* out) {
    if (d->json_mode) {
        mz_diag_render_json(d, out);
        return;
    }
    Palette pal;
    palette_init(&pal, d->color);

    int sup = 0;
    for (int i = 0; i < d->count; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->suppressed && !d->verbose) { sup++; continue; }
        render_one_text(out, d, it, &pal);
    }
    if (sup > 0) {
        fprintf(out, "%s%d related diagnostic(s) suppressed (re-run with --verbose to show them)%s\n",
                pal.dim, sup, pal.reset);
    }
}
