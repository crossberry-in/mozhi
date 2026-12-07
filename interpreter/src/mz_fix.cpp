/*
 * mz_fix.cpp — Safe auto-fix framework (see include/mz_fix.h).
 *
 * Deterministic, narrow rewrites tied to registered diagnostics:
 *   - SRC002/LEX001: a lone '^' outside strings/comments is the power
 *     operator in most languages; Mozhi writes it as '**' (the exact
 *     advice the LEX001 help text has always given)
 *   - SRC001/LEX003: unknown escape sequences are made literal by
 *     doubling the backslash (the LEX003 warning advice)
 *
 * Scanning is string/comment aware and never modifies anything.
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "mz_fix.h"

#include <stdlib.h>
#include <string.h>

static int is_known_escape(char c) {
    switch (c) {
        case 'n': case 't': case 'r': case '0': case '\\': case '"':
        case '\'': case 'a': case 'b': case 'f': case 'v': case 'e':
        case 'x': case 'u': case '\n':
            return 1;
    }
    return 0;
}

int mz_fix_scan(const char* src, MzFixCandidate* out, int max) {
    if (!src || !out || max <= 0) return 0;
    int n = 0;
    int line = 1, col = 1;
    int in_string = 0, in_line_comment = 0, in_block_comment = 0;
    int escaped = 0;

    for (const char* p = src; *p; p++) {
        char c = *p;
        if (c == '\n') {
            line++; col = 1;
            in_line_comment = 0;
            /* a backslash-newline continuation is not a Mozhi thing;
             * reset string escape tracking conservatively */
            continue;
        }

        if (in_line_comment) { col++; continue; }
        if (in_block_comment) {
            if (c == '*' && p[1] == '/') { in_block_comment = 0; p++; col += 2; continue; }
            col++;
            continue;
        }
        if (in_string) {
            if (escaped) {
                if (!is_known_escape(c) && n < max) {
                    MzFixCandidate* fx = &out[n++];
                    memset(fx, 0, sizeof(*fx));
                    fx->line = line; fx->column = col - 1;
                    snprintf(fx->old_text, sizeof(fx->old_text), "\\%c", c);
                    snprintf(fx->new_text, sizeof(fx->new_text), "\\\\%c", c);
                    snprintf(fx->code, sizeof(fx->code), "LEX003");
                    snprintf(fx->description, sizeof(fx->description),
                             "make the unknown escape sequence \\%c literal by doubling the backslash", c);
                }
                escaped = 0;
                col++;
                continue;
            }
            if (c == '\\') { escaped = 1; col++; continue; }
            if (c == '"') { in_string = 0; col++; continue; }
            col++;
            continue;
        }

        /* outside strings and comments */
        if (c == '/' && p[1] == '/') { in_line_comment = 1; p++; col += 2; continue; }
        if (c == '/' && p[1] == '*') { in_block_comment = 1; p++; col += 2; continue; }
        if (c == '"') { in_string = 1; col++; continue; }
        if (c == '#' ) { in_line_comment = 1; col++; continue; }

        if (c == '^' && n < max) {
            /* conservative: never touch '^' adjacent to other '^'s */
            if (p[1] != '^' && (p == src || p[-1] != '^')) {
                MzFixCandidate* fx = &out[n++];
                memset(fx, 0, sizeof(*fx));
                fx->line = line; fx->column = col;
                snprintf(fx->old_text, sizeof(fx->old_text), "^");
                snprintf(fx->new_text, sizeof(fx->new_text), "**");
                snprintf(fx->code, sizeof(fx->code), "LEX001");
                snprintf(fx->description, sizeof(fx->description),
                         "replace '^' with the Mozhi power operator '**'");
            }
            col++;
            continue;
        }
        col++;
    }
    return n;
}

/* Rewrite `source` applying candidates in one pass (candidates may
 * share a line; they are applied by exact old_text match at their
 * code-point column). Returns a malloc'd new source or NULL. */
static char* apply_fixes(const char* src, const MzFixCandidate* fixes, int n) {
    size_t cap = strlen(src) * 2 + 64;
    char* outbuf = (char*)malloc(cap);
    if (!outbuf) return NULL;
    size_t o = 0;

    int line = 1, col = 1;
    int in_string = 0, in_line_comment = 0, in_block_comment = 0, escaped = 0;
    for (const char* p = src; *p;) {
        char c = *p;
        if (c == '\n') {
            outbuf[o++] = '\n'; line++; col = 1;
            in_line_comment = 0;
            p++;
            continue;
        }
        if (in_line_comment) { outbuf[o++] = c; p++; col++; continue; }
        if (in_block_comment) {
            outbuf[o++] = c; p++; col++;
            if (c == '*' && *p == '/') { outbuf[o++] = '/'; p++; col++; in_block_comment = 0; }
            continue;
        }
        if (in_string) {
            if (escaped) {
                /* check for a fix at this position (the escape char) */
                int handled = 0;
                for (int i = 0; i < n; i++) {
                    if (fixes[i].line == line && fixes[i].column == col - 1 &&
                        strlen(fixes[i].new_text) > 0) {
                        for (const char* q = fixes[i].new_text; *q; q++)
                            outbuf[o++] = *q;
                        handled = 1;
                        break;
                    }
                }
                if (!handled) {
                    outbuf[o++] = c;
                }
                escaped = 0;
                p++; col++;
                continue;
            }
            if (c == '\\') { escaped = 1; outbuf[o++] = c; p++; col++; continue; }
            if (c == '"') { in_string = 0; outbuf[o++] = c; p++; col++; continue; }
            outbuf[o++] = c; p++; col++;
            continue;
        }

        if (c == '/' && p[1] == '/') {
            in_line_comment = 1;
            outbuf[o++] = '/'; outbuf[o++] = '/'; p += 2; col += 2; continue;
        }
        if (c == '/' && p[1] == '*') {
            in_block_comment = 1;
            outbuf[o++] = '/'; outbuf[o++] = '*'; p += 2; col += 2; continue;
        }
        if (c == '"') { in_string = 1; outbuf[o++] = c; p++; col++; continue; }
        if (c == '#') { in_line_comment = 1; outbuf[o++] = c; p++; col++; continue; }

        /* check for a fix at this position */
        int handled = 0;
        for (int i = 0; i < n; i++) {
            if (fixes[i].line == line && fixes[i].column == col &&
                fixes[i].old_text[0] == '^') {
                for (const char* q = fixes[i].new_text; *q; q++)
                    outbuf[o++] = *q;
                handled = 1;
                break;
            }
        }
        if (handled) { p++; col++; continue; }
        outbuf[o++] = c; p++; col++;
    }
    outbuf[o] = 0;
    return outbuf;
}

int mz_fix_apply(const char* path, const char* source,
                 const MzFixCandidate* fixes, int n) {
    if (!path || !source || n <= 0) return 0;
    char* rewritten = apply_fixes(source, fixes, n);
    if (!rewritten) return -1;

    /* backup next to the target */
    {
        char bak[1024];
        snprintf(bak, sizeof(bak), "%s.bak", path);
        FILE* b = fopen(bak, "w");
        if (b) { fputs(source, b); fclose(b); }
    }

    FILE* f = fopen(path, "w");
    if (!f) { free(rewritten); return -1; }
    fputs(rewritten, f);
    fclose(f);
    free(rewritten);
    return n;
}
