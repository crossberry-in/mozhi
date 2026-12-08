/*
 * py_frontend.cpp — Python-subset language frontend (conversion to Mozhi).
 *
 * Real parser: tokenizer (indentation-aware) + recursive-descent parser +
 * direct emitter of Mozhi source text. No regex translation, no Python
 * interpreter, no subprocess, no network. Imported source is parsed only —
 * nothing is executed during conversion (spec section 2).
 *
 * The emitted Mozhi text is the textual IR consumed by the normal `mz`
 * pipeline; the import path re-parses it, so the converted output is
 * validated by the Mozhi parser before it ever runs.
 *
 * Diagnostics are explicit and positioned (PYFR###). Conversion is
 * fail-fast: the first unsupported construct aborts with a diagnostic
 * naming the construct and the Python source position.
 *
 * See docs/UNIVERSAL_IMPORT.md for the supported subset, semantic
 * divergence table, and resource limits.
 */
#include "py_frontend.h"
#include "mz_diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>

/* ===================== string builder ===================== */

typedef struct {
    char* buf;
    size_t len, cap;
} SB;

static int sb_grow(SB* sb, size_t need) {
    if (sb->len + need + 1 <= sb->cap) return 1;
    size_t ncap = sb->cap ? sb->cap : 256;
    while (ncap < sb->len + need + 1) ncap *= 2;
    char* nb = (char*)realloc(sb->buf, ncap);
    if (!nb) return 0;
    sb->buf = nb;
    sb->cap = ncap;
    return 1;
}

static int sb_addf(SB* sb, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0 || !sb_grow(sb, (size_t)need)) { va_end(ap2); return 0; }
    vsnprintf(sb->buf + sb->len, (size_t)need + 1, fmt, ap2);
    va_end(ap2);
    sb->len += (size_t)need;
    return 1;
}

static int sb_addn(SB* sb, const char* s, size_t n) {
    if (!sb_grow(sb, n)) return 0;
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = 0;
    return 1;
}

/* ===================== tokens ===================== */

typedef enum {
    PT_EOF, PT_NEWLINE, PT_INDENT, PT_DEDENT,
    PT_IDENT, PT_INT, PT_FLOAT, PT_STRING,
    PT_KW_DEF, PT_KW_IF, PT_KW_ELIF, PT_KW_ELSE, PT_KW_WHILE, PT_KW_FOR,
    PT_KW_IN, PT_KW_BREAK, PT_KW_CONTINUE, PT_KW_RETURN, PT_KW_PASS,
    PT_KW_AND, PT_KW_OR, PT_KW_NOT, PT_KW_TRUE, PT_KW_FALSE, PT_KW_NONE,
    PT_KW_RESERVED,          /* python keyword not supported by v0.1 */
    PT_OP                    /* operator / delimiter (span in start..len) */
} PyTokType;

typedef struct {
    PyTokType type;
    const char* start;   /* source span (IDENT / INT / FLOAT / OP) */
    size_t len;
    char* text;          /* decoded STRING payload (malloc'd) or NULL */
    long long ival;      /* decoded INT */
    double fval;         /* decoded FLOAT */
    int line, col;       /* 1-based */
} PyTok;

static const char* PT_NAME[] = {
    "EOF", "newline", "indent", "dedent",
    "identifier", "integer", "float", "string",
    "'def'", "'if'", "'elif'", "'else'", "'while'", "'for'",
    "'in'", "'break'", "'continue'", "'return'", "'pass'",
    "'and'", "'or'", "'not'", "'True'", "'False'", "'None'",
    "python keyword", "operator"
};

/* ===================== context ===================== */

typedef struct {
    /* input */
    const char* src;
    size_t len;
    size_t pos;
    int line, col;
    /* tokenizer state */
    int indents[PY_MAX_INDENT];
    int indent_top;
    int bracket_depth;
    int line_start;          /* next token begins a logical line */
    int pending_dedent;      /* count of DEDENT tokens still to emit */
    PyTok* toks;
    int tok_count, tok_cap;
    long long tok_total;
    int p;                   /* parser cursor into toks */
    /* output */
    SB* out;                 /* current emission target (redirectable) */
    int emit_indent;
    int used_math;           /* emitted text needs `import math` */
    /* diagnostics */
    PyDiagList* diags;
    int failed;
    int def_depth;           /* nested-def detection */
    int body_emitted;        /* current suite produced any statement */
} PyCtx;

static void py_diag(PyCtx* c, const char* code, int line, int col,
                    const char* fmt, ...) {
    if (!c->diags) { c->failed = 1; return; }
    if (c->diags->count < PY_MAX_DIAGS) {
        PyDiag* d = &c->diags->items[c->diags->count];
        memset(d, 0, sizeof(*d));
        snprintf(d->code, sizeof(d->code), "%s", code);
        d->line = line;
        d->col = col;
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(d->message, sizeof(d->message), fmt, ap);
        va_end(ap);
        c->diags->count++;
    }
    c->diags->total++;
    c->failed = 1;
}

#define PY_FAIL(c) do { if ((c)->failed) return 0; } while (0)
#define PY_FAILP(c) do { if ((c)->failed) return NULL; } while (0)
#define PY_FAILV(c) do { if ((c)->failed) return; } while (0)

/* ===================== tokenizer ===================== */

static int py_tok_push(PyCtx* c, PyTok t) {
    if (c->tok_count >= c->tok_cap) {
        int ncap = c->tok_cap ? c->tok_cap * 2 : 1024;
        PyTok* nt = (PyTok*)realloc(c->toks, (size_t)ncap * sizeof(PyTok));
        if (!nt) return 0;
        c->toks = nt;
        c->tok_cap = ncap;
    }
    c->toks[c->tok_count++] = t;
    return 1;
}

static int py_advance(PyCtx* c) {
    if (c->pos >= c->len) return 0;
    if (c->src[c->pos] == '\n') { c->line++; c->col = 1; }
    else c->col++;
    c->pos++;
    return 1;
}

static PyTokType py_keyword_type(const char* s, size_t n) {
    /* Exact-match keyword table (no abbreviations). */
    static const struct { const char* w; PyTokType t; } kws[] = {
        { "def", PT_KW_DEF }, { "if", PT_KW_IF }, { "elif", PT_KW_ELIF },
        { "else", PT_KW_ELSE }, { "while", PT_KW_WHILE }, { "for", PT_KW_FOR },
        { "in", PT_KW_IN }, { "break", PT_KW_BREAK },
        { "continue", PT_KW_CONTINUE }, { "return", PT_KW_RETURN },
        { "pass", PT_KW_PASS }, { "and", PT_KW_AND }, { "or", PT_KW_OR },
        { "not", PT_KW_NOT }, { "True", PT_KW_TRUE }, { "False", PT_KW_FALSE },
        { "None", PT_KW_NONE },
        /* reserved python keywords: grammar recognized, not supported */
        { "class", PT_KW_RESERVED }, { "try", PT_KW_RESERVED },
        { "except", PT_KW_RESERVED }, { "finally", PT_KW_RESERVED },
        { "with", PT_KW_RESERVED }, { "lambda", PT_KW_RESERVED },
        { "global", PT_KW_RESERVED }, { "nonlocal", PT_KW_RESERVED },
        { "import", PT_KW_RESERVED }, { "from", PT_KW_RESERVED },
        { "as", PT_KW_RESERVED }, { "assert", PT_KW_RESERVED },
        { "del", PT_KW_RESERVED }, { "raise", PT_KW_RESERVED },
        { "yield", PT_KW_RESERVED }, { "async", PT_KW_RESERVED },
        { "await", PT_KW_RESERVED }, { "match", PT_KW_RESERVED },
        { "case", PT_KW_RESERVED }, { "is", PT_KW_RESERVED },
        { NULL, PT_EOF }
    };
    for (int i = 0; kws[i].w; i++) {
        if (strlen(kws[i].w) == n && memcmp(s, kws[i].w, n) == 0) return kws[i].t;
    }
    return PT_IDENT;
}

/* Decode a python string body (between the quotes). Returns malloc'd text
 * or NULL with a diagnostic emitted. */
static char* py_decode_string(PyCtx* c, const char* body, size_t n,
                              int line, int col) {
    SB sb = {0};
    size_t i = 0;
    while (i < n) {
        char ch = body[i];
        if (ch == '\\') {
            if (i + 1 >= n) {
                py_diag(c, "PYFR002", line, col, "unterminated string literal");
                free(sb.buf);
                return NULL;
            }
            char e = body[i + 1];
            switch (e) {
                case 'n': sb_addn(&sb, "\n", 1); i += 2; break;
                case 't': sb_addn(&sb, "\t", 1); i += 2; break;
                case 'r': sb_addn(&sb, "\r", 1); i += 2; break;
                case '\\': sb_addn(&sb, "\\", 1); i += 2; break;
                case '\'': sb_addn(&sb, "'", 1); i += 2; break;
                case '"': sb_addn(&sb, "\"", 1); i += 2; break;
                case '0':
                    py_diag(c, "PYFR001", line, col,
                            "NUL characters in string literals are not supported "
                            "by the python frontend v" PY_FRONTEND_VERSION);
                    free(sb.buf);
                    return NULL;
                case '\n':
                    py_diag(c, "PYFR001", line, col,
                            "string escape '\\<newline>' is not supported by the "
                            "python frontend v" PY_FRONTEND_VERSION);
                    free(sb.buf);
                    return NULL;
                default: {
                    char bad[2] = { e, 0 };
                    py_diag(c, "PYFR001", line, col,
                            "string escape '\\%s' is not supported by the python "
                            "frontend v" PY_FRONTEND_VERSION
                            " (supported: \\n \\t \\r \\\\ \\' \\\" \\0)", bad);
                    free(sb.buf);
                    return NULL;
                }
            }
        } else {
            sb_addn(&sb, &ch, 1);
            i++;
        }
    }
    return sb.buf ? sb.buf : strdup("");
}

static int py_read_string(PyCtx* c, PyTok* t, int line, int col) {
    char quote = c->src[c->pos];
    /* triple quotes and string prefixes are rejected up front */
    py_advance(c); /* opening quote */
    const char* body = c->src + c->pos;
    size_t cap = 0;
    int closed = 0;
    while (c->pos < c->len) {
        char ch = c->src[c->pos];
        if (ch == '\\' && c->pos + 1 < c->len) { py_advance(c); py_advance(c); cap += 2; continue; }
        if (ch == quote) { closed = 1; break; }
        if (ch == '\n') {
            py_diag(c, "PYFR002", line, col, "unterminated string literal");
            return 0;
        }
        py_advance(c);
        cap++;
    }
    if (!closed) {
        py_diag(c, "PYFR002", line, col, "unterminated string literal");
        return 0;
    }
    char* decoded = py_decode_string(c, body, cap, line, col);
    if (!decoded) return 0;
    t->type = PT_STRING;
    t->text = decoded;
    py_advance(c); /* closing quote */
    return 1;
}

static int py_read_number(PyCtx* c, PyTok* t, int line, int col) {
    const char* s = c->src + c->pos;
    size_t n = 0;
    /* numeric prefixes are not supported in v0.1 */
    size_t remain = c->len - c->pos;
    if (remain >= 2 && s[0] == '0' &&
        (s[1] == 'x' || s[1] == 'X' || s[1] == 'o' || s[1] == 'O' ||
         s[1] == 'b' || s[1] == 'B')) {
        py_diag(c, "PYFR001", line, col,
                "hex/octal/binary numeric literals are not supported by the "
                "python frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    int is_float = 0;
    while (c->pos < c->len && (isdigit((unsigned char)c->src[c->pos]) || c->src[c->pos] == '_')) {
        if (c->src[c->pos] == '_') {
            py_diag(c, "PYFR001", line, col,
                    "underscore digit separators are not supported by the "
                    "python frontend v" PY_FRONTEND_VERSION);
            return 0;
        }
        py_advance(c);
        n++;
    }
    if (c->pos < c->len && c->src[c->pos] == '.') {
        is_float = 1;
        py_advance(c);
        n++;
        while (c->pos < c->len && isdigit((unsigned char)c->src[c->pos])) { py_advance(c); n++; }
    }
    if (c->pos < c->len && (c->src[c->pos] == 'e' || c->src[c->pos] == 'E')) {
        size_t save_pos = c->pos;
        int save_line = c->line, save_col = c->col;
        py_advance(c);
        n++;
        if (c->pos < c->len && (c->src[c->pos] == '+' || c->src[c->pos] == '-')) { py_advance(c); n++; }
        if (c->pos >= c->len || !isdigit((unsigned char)c->src[c->pos])) {
            /* not an exponent after all (e.g. `2e` is invalid; report) */
            (void)save_pos; (void)save_line; (void)save_col;
            py_diag(c, "PYFR002", line, col, "invalid numeric literal");
            return 0;
        }
        is_float = 1;
        while (c->pos < c->len && isdigit((unsigned char)c->src[c->pos])) { py_advance(c); n++; }
    }
    if (c->pos < c->len && (c->src[c->pos] == 'j' || c->src[c->pos] == 'J')) {
        py_diag(c, "PYFR001", line, col,
                "imaginary literals are not supported by the python "
                "frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    if (c->pos < c->len && (isalpha((unsigned char)c->src[c->pos]) || c->src[c->pos] == '_')) {
        py_diag(c, "PYFR002", line, col, "invalid numeric literal");
        return 0;
    }
    errno = 0;
    if (is_float) {
        t->type = PT_FLOAT;
        t->fval = strtod(s, NULL);
    } else {
        t->type = PT_INT;
        t->ival = strtoll(s, NULL, 10);
        if (errno == ERANGE) {
            py_diag(c, "PYFR005", line, col,
                    "integer literal out of 64-bit range");
            return 0;
        }
    }
    t->start = s;
    t->len = n;
    return 1;
}

static int py_read_ident(PyCtx* c, PyTok* t, int line, int col) {
    const char* s = c->src + c->pos;
    size_t n = 0;
    while (c->pos < c->len &&
           (isalnum((unsigned char)c->src[c->pos]) || c->src[c->pos] == '_')) {
        py_advance(c);
        n++;
    }
    /* string prefixes (f"...", r'...', b"...") are rejected explicitly */
    if (c->pos < c->len && (c->src[c->pos] == '"' || c->src[c->pos] == '\'')) {
        py_diag(c, "PYFR001", line, col,
                "string literal prefixes (f-strings, raw, bytes) are not "
                "supported by the python frontend v" PY_FRONTEND_VERSION
                " — use plain '...' / \"...\" strings and + concatenation");
        return 0;
    }
    t->start = s;
    t->len = n;
    t->type = py_keyword_type(s, n);
    return 1;
}

/* Longest-match operator table. */
static const char* const PY_OPS[] = {
    "**=", "//=", "==", "!=", "<=", ">=", "+=", "-=", "*=", "/=", "%=",
    "**", "//", "(", ")", "[", "]", "{", "}", ",", ":", ".", ";", "=",
    "+", "-", "*", "/", "%", "<", ">", NULL
};

static int py_read_op(PyCtx* c, PyTok* t, int line, int col) {
    for (int i = 0; PY_OPS[i]; i++) {
        size_t n = strlen(PY_OPS[i]);
        if (c->len - c->pos >= n && memcmp(c->src + c->pos, PY_OPS[i], n) == 0) {
            for (size_t k = 0; k < n; k++) py_advance(c);
            t->type = PT_OP;
            t->start = PY_OPS[i];
            t->len = n;
            /* bracket depth tracking for implicit line joining */
            if (n == 1) {
                char ch = PY_OPS[i][0];
                if (ch == '(' || ch == '[' || ch == '{') c->bracket_depth++;
                else if (ch == ')' || ch == ']' || ch == '}') {
                    if (c->bracket_depth > 0) c->bracket_depth--;
                }
            }
            return 1;
        }
    }
    {
        char bad[8] = {0};
        bad[0] = c->src[c->pos];
        py_diag(c, "PYFR001", line, col,
                "unsupported character '%s' in python source "
                "(bitwise, walrus, matrix-multiply and decorator syntax is "
                "outside the frontend v" PY_FRONTEND_VERSION " subset)", bad);
    }
    return 0;
}

/* Compute the indentation of the line starting at the current position.
 * Skips blank/comment-only lines entirely. On entry the caller guarantees
 * bracket_depth == 0. Returns: 1 = structure token stored in *t (INDENT or
 * first DEDENT of a multi-level dedent), 2 = no structure token needed
 * (same indent), 0 = error. Position is left at the first content char. */
static int py_handle_indent(PyCtx* c, PyTok* t) {
    size_t save_pos = c->pos;
    int save_line = c->line, save_col = c->col;
    int spaces = 0;
    while (c->pos < c->len && c->src[c->pos] == ' ') { py_advance(c); spaces++; }
    /* blank or comment-only line: no structure tokens */
    if (c->pos >= c->len || c->src[c->pos] == '\n' || c->src[c->pos] == '#') {
        c->pos = save_pos; c->line = save_line; c->col = save_col;
        return 2; /* skip line */
    }
    if (c->pos < c->len && c->src[c->pos] == '\t') {
        py_diag(c, "PYFR002", c->line, c->col,
                "tab in indentation — use spaces only for python indentation");
        return 0;
    }
    int cur = c->indents[c->indent_top];
    if (spaces > cur) {
        if (c->indent_top + 1 >= PY_MAX_INDENT) {
            py_diag(c, "PYFR003", c->line, c->col, "indentation nesting too deep");
            return 0;
        }
        c->indents[++c->indent_top] = spaces;
        t->type = PT_INDENT;
        return 1;
    }
    if (spaces < cur) {
        /* multi-level dedent: emit one DEDENT now and queue the rest */
        int target = c->indent_top;
        while (target > 0 && c->indents[target] > spaces) target--;
        if (c->indents[target] != spaces) {
            py_diag(c, "PYFR002", c->line, c->col,
                    "unindent does not match any outer indentation level");
            return 0;
        }
        c->pending_dedent = c->indent_top - target - 1;
        c->indent_top = target;
        t->type = PT_DEDENT;
        return 1;
    }
    return 2; /* same indent: no structure token, proceed */
}

/* One-token-per-call state machine. Never pushes to the token array. */
static int py_next_token(PyCtx* c, PyTok* t) {
    for (;;) {
        memset(t, 0, sizeof(*t));
        /* queued DEDENTs from a multi-level dedent go out first */
        if (c->pending_dedent > 0) {
            c->pending_dedent--;
            t->type = PT_DEDENT;
            t->line = c->line;
            t->col = c->col;
            return 1;
        }
        if (c->pos >= c->len) {
            /* EOF: close the logical line, then pop all indents */
            if (c->bracket_depth == 0 && !c->line_start) {
                c->line_start = 1;
                t->type = PT_NEWLINE;
                t->line = c->line;
                t->col = c->col;
                return 1;
            }
            if (c->indent_top > 0) {
                c->indent_top--;
                t->type = PT_DEDENT;
                t->line = c->line;
                t->col = c->col;
                return 1;
            }
            t->type = PT_EOF;
            t->line = c->line;
            t->col = c->col;
            return 1;
        }
        char ch = c->src[c->pos];
        t->line = c->line;
        t->col = c->col;
        if (ch == '\r') { py_advance(c); continue; }
        if (ch == '\n') {
            py_advance(c);
            if (c->bracket_depth > 0) continue; /* implicit line join */
            if (!c->line_start) {
                c->line_start = 1;
                t->type = PT_NEWLINE;
                t->line = c->line;
                t->col = 1;
                return 1;
            }
            continue;
        }
        /* line-start structure (indentation) must be computed BEFORE any
         * leading spaces are consumed */
        if (c->line_start && c->bracket_depth == 0) {
            int r = py_handle_indent(c, t);
            if (r == 0) return 0;
            if (r == 1) {
                c->line_start = 0;
                c->tok_total++;
                if (c->tok_total > PY_MAX_TOKENS) {
                    py_diag(c, "PYFR003", t->line, t->col,
                            "source exceeds the token limit (%d tokens)", PY_MAX_TOKENS);
                    return 0;
                }
                return 1; /* INDENT or first DEDENT */
            }
            c->line_start = 0; /* r == 2: same indent / blank line skipped */
            continue;
        }
        if (ch == ' ') { py_advance(c); continue; }
        if (ch == '\\') {
            /* explicit line continuation */
            if (c->pos + 1 < c->len && c->src[c->pos + 1] == '\n') {
                py_advance(c); py_advance(c);
                continue;
            }
            py_diag(c, "PYFR001", c->line, c->col,
                    "stray backslash (only end-of-line continuation is supported)");
            return 0;
        }
        if (ch == '#') {
            while (c->pos < c->len && c->src[c->pos] != '\n') py_advance(c);
            continue;
        }
        if (c->line_start && c->bracket_depth == 0) {
            int r = py_handle_indent(c, t);
            if (r == 0) return 0;
            if (r == 1) {
                c->line_start = 0;
                c->tok_total++;
                if (c->tok_total > PY_MAX_TOKENS) {
                    py_diag(c, "PYFR003", t->line, t->col,
                            "source exceeds the token limit (%d tokens)", PY_MAX_TOKENS);
                    return 0;
                }
                return 1; /* INDENT or first DEDENT */
            }
            c->line_start = 0; /* r == 2: same indent / blank line skipped */
            continue;
        }
        /* ordinary token */
        if (isalpha((unsigned char)ch) || ch == '_') {
            if (!py_read_ident(c, t, t->line, t->col)) return 0;
        } else if (isdigit((unsigned char)ch)) {
            if (!py_read_number(c, t, t->line, t->col)) return 0;
        } else if (ch == '"' || ch == '\'') {
            if (!py_read_string(c, t, t->line, t->col)) return 0;
        } else {
            if (!py_read_op(c, t, t->line, t->col)) return 0;
        }
        c->tok_total++;
        if (c->tok_total > PY_MAX_TOKENS) {
            py_diag(c, "PYFR003", t->line, t->col,
                    "source exceeds the token limit (%d tokens)", PY_MAX_TOKENS);
            return 0;
        }
        return 1;
    }
}

/* Tokenize the whole source into c->toks. py_next_token returns one
 * token per call and never pushes; the caller owns the token array. */
static int py_tokenize(PyCtx* c) {
    PyTok t;
    for (;;) {
        if (!py_next_token(c, &t)) return 0;
        if (!py_tok_push(c, t)) {
            py_diag(c, "PYFR003", t.line, t.col, "out of memory while tokenizing");
            return 0;
        }
        if (t.type == PT_EOF) return !c->failed;
    }
}

/* ===================== parser + emitter =====================
 * Single-pass: recursive descent over the token array, emitting Mozhi
 * source text as we go. Rewritten constructs (floor division, floored
 * modulo, len, range headers) parse operands into a scratch buffer first,
 * so the emitted text is always correctly wrapped.
 * The parser state: c->p is the current token index. */

static int py_parse_statement(PyCtx* c, int depth);
static int py_parse_expr(PyCtx* c, int depth);
static int py_parse_unary(PyCtx* c, int depth);

static PyTok* py_cur(PyCtx* c) { return &c->toks[c->p]; }
static PyTok* py_peek_tok(PyCtx* c) {
    return (c->p + 1 < c->tok_count) ? &c->toks[c->p + 1] : &c->toks[c->tok_count - 1];
}
static void py_bump(PyCtx* c) { if (c->p + 1 < c->tok_count) c->p++; }

static int py_is(PyCtx* c, PyTokType ty) { return py_cur(c)->type == ty; }
static int py_is_op(PyCtx* c, const char* op) {
    PyTok* t = py_cur(c);
    return t->type == PT_OP && t->len == strlen(op) && memcmp(t->start, op, t->len) == 0;
}
static int py_is_kw(PyCtx* c, const char* kw) {
    /* keyword check by span (used for 'elif'/'else'/range before kw tokens) */
    PyTok* t = py_cur(c);
    return (t->type >= PT_KW_DEF && t->type <= PT_KW_NONE) && t->len == strlen(kw) &&
           memcmp(t->start, kw, t->len) == 0;
}

static void py_nl(PyCtx* c) {
    if (c->emit_indent > 0) sb_addf(c->out, "\n%*s", c->emit_indent * 4, "");
    else sb_addf(c->out, "\n");
}

static int py_expect_op(PyCtx* c, const char* op) {
    if (py_is_op(c, op)) { py_bump(c); return 1; }
    py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
            "expected '%s' but found %s", op, PT_NAME[py_cur(c)->type]);
    return 0;
}

/* A logical line must end with a newline (tokenizer guarantees one at
 * EOF), optionally after ';'-separated statements. */
static int py_end_of_line(PyCtx* c) {
    PyTokType t = py_cur(c)->type;
    return t == PT_NEWLINE || t == PT_EOF || t == PT_DEDENT;
}

/* ---------------- block emission ---------------- */

static void py_open_block(PyCtx* c) {
    sb_addf(c->out, " {");
    c->emit_indent++;
    c->body_emitted = 0;
}

static void py_close_block(PyCtx* c) {
    if (!c->body_emitted) {
        py_nl(c);
        sb_addf(c->out, "null");
        c->body_emitted = 1;
    }
    c->emit_indent--;
    py_nl(c);
    sb_addf(c->out, "}");
}

/* Parse a suite after ':'. Handles both the indented-block form and the
 * inline single-statement form. The opening " {" must already be emitted
 * (caller uses py_open_block). */
static int py_parse_suite(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (depth > PY_MAX_DEPTH) {
        py_diag(c, "PYFR003", py_cur(c)->line, py_cur(c)->col, "nesting too deep");
        return 0;
    }
    if (py_is(c, PT_NEWLINE)) {
        py_bump(c);
        if (!py_is(c, PT_INDENT)) {
            py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                    "expected an indented block after ':'");
            return 0;
        }
        py_bump(c);
        /* emit_indent was already raised by py_open_block */
        while (!py_is(c, PT_DEDENT) && !py_is(c, PT_EOF)) {
            PY_FAIL(c);
            if (py_is(c, PT_NEWLINE)) { py_bump(c); continue; }
            if (!py_parse_statement(c, depth + 1)) return 0;
            PY_FAIL(c);
        }
        if (!py_is(c, PT_DEDENT)) {
            py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                    "unexpected end of indented block");
            return 0;
        }
        py_bump(c);
        if (!c->body_emitted) {
            py_nl(c);
            sb_addf(c->out, "null");
            c->body_emitted = 1;
        }
        return 1;
    }
    /* inline suite: exactly one simple statement on the same line */
    py_nl(c);
    if (!py_parse_statement(c, depth + 1)) return 0;
    c->body_emitted = 1;
    return 1;
}

/* ---------------- statements ---------------- */

static char* py_capture(PyCtx* c, int depth, int (*fn)(PyCtx*, int)) {
    SB scratch = {0};
    SB* saved = c->out;
    c->out = &scratch;
    int r = fn(c, depth + 1);
    c->out = saved;
    if (!r || c->failed) { free(scratch.buf); return NULL; }
    return scratch.buf ? scratch.buf : strdup("");
}

static int py_parse_def(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (c->def_depth > 0) {
        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                "nested function definitions are not supported by the python "
                "frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    py_bump(c); /* def */
    py_nl(c);
    if (!py_is(c, PT_IDENT)) {
        py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                "expected function name after 'def'");
        return 0;
    }
    PyTok name = *py_cur(c);
    py_bump(c);
    sb_addn(c->out, "fn ", 3);
    sb_addn(c->out, name.start, name.len);
    if (!py_expect_op(c, "(")) return 0;
    sb_addf(c->out, "(");
    int seen_default = 0;
    int nparams = 0;
    if (!py_is_op(c, ")")) {
        for (;;) {
            PY_FAIL(c);
            if (!py_is(c, PT_IDENT)) {
                py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                        "expected parameter name");
                return 0;
            }
            sb_addn(c->out, py_cur(c)->start, py_cur(c)->len);
            py_bump(c);
            if (py_is_op(c, ":")) {
                py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                        "parameter type annotations are not supported by the "
                        "python frontend v" PY_FRONTEND_VERSION);
                return 0;
            }
            if (py_is_op(c, "=")) {
                py_bump(c);
                seen_default = 1;
                sb_addf(c->out, "=");
                if (!py_parse_expr(c, depth + 1)) return 0;
            } else if (seen_default) {
                py_diag(c, "PYFR004", py_cur(c)->line, py_cur(c)->col,
                        "non-default parameter follows a default parameter");
                return 0;
            }
            nparams++;
            if (py_is_op(c, ",")) { py_bump(c); sb_addf(c->out, ", "); continue; }
            break;
        }
    }
    if (!py_expect_op(c, ")")) return 0;
    sb_addf(c->out, ")");
    if (py_is_op(c, "->")) {
        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                "return type annotations are not supported by the python "
                "frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    if (!py_expect_op(c, ":")) return 0;
    (void)nparams;
    c->def_depth++;
    py_open_block(c);
    int ok = py_parse_suite(c, depth + 1);
    c->def_depth--;
    if (ok) py_close_block(c);
    return ok;
}

static int py_parse_if(PyCtx* c, int depth) {
    PY_FAIL(c);
    py_bump(c); /* if */
    py_nl(c);
    sb_addf(c->out, "if ");
    if (!py_parse_expr(c, depth + 1)) return 0;
    if (!py_expect_op(c, ":")) return 0;
    py_open_block(c);
    if (!py_parse_suite(c, depth + 1)) return 0;
    py_close_block(c);
    while (py_is_kw(c, "elif")) {
        PY_FAIL(c);
        py_bump(c);
        sb_addf(c->out, " else if ");
        if (!py_parse_expr(c, depth + 1)) return 0;
        if (!py_expect_op(c, ":")) return 0;
        py_open_block(c);
        if (!py_parse_suite(c, depth + 1)) return 0;
        py_close_block(c);
    }
    if (py_is_kw(c, "else")) {
        py_bump(c);
        if (!py_expect_op(c, ":")) return 0;
        sb_addf(c->out, " else");
        py_open_block(c);
        if (!py_parse_suite(c, depth + 1)) return 0;
        py_close_block(c);
    }
    return 1;
}

static int py_parse_while(PyCtx* c, int depth) {
    PY_FAIL(c);
    py_bump(c); /* while */
    py_nl(c);
    sb_addf(c->out, "while ");
    if (!py_parse_expr(c, depth + 1)) return 0;
    if (!py_expect_op(c, ":")) return 0;
    py_open_block(c);
    if (!py_parse_suite(c, depth + 1)) return 0;
    py_close_block(c);
    return 1;
}

static int py_range_step_literal(const char* s, long long* out_val) {
    /* step must be an integer literal, optionally negated */
    const char* p = s;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    if (!isdigit((unsigned char)*p)) return 0;
    char* end = NULL;
    long long v = strtoll(p, &end, 10);
    if (!end || *end != 0) return 0;
    *out_val = neg ? -v : v;
    return 1;
}

static int py_parse_for(PyCtx* c, int depth) {
    PY_FAIL(c);
    py_bump(c); /* for */
    py_nl(c);
    if (!py_is(c, PT_IDENT)) {
        py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                "expected loop variable after 'for'");
        return 0;
    }
    PyTok var = *py_cur(c);
    py_bump(c);
    if (!py_is_kw(c, "in")) {
        py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                "expected 'in' after the loop variable");
        return 0;
    }
    py_bump(c);
    /* range(...) header → C-style for */
    if (py_is(c, PT_IDENT) && py_peek_tok(c)->type == PT_OP &&
        py_peek_tok(c)->len == 1 && py_peek_tok(c)->start[0] == '(' &&
        py_cur(c)->len == 5 && memcmp(py_cur(c)->start, "range", 5) == 0) {
        py_bump(c); /* range */
        py_bump(c); /* ( */
        char* args[3] = {0, 0, 0};
        int nargs = 0;
        if (!py_is_op(c, ")")) {
            for (;;) {
                PY_FAIL(c);
                if (nargs >= 3) {
                    py_diag(c, "PYFR004", py_cur(c)->line, py_cur(c)->col,
                            "range() takes at most 3 arguments");
                    return 0;
                }
                args[nargs] = py_capture(c, depth + 1, py_parse_expr);
                PY_FAIL(c);
                nargs++;
                if (py_is_op(c, ",")) { py_bump(c); continue; }
                break;
            }
        }
        if (!py_expect_op(c, ")")) { for (int i = 0; i < 3; i++) free(args[i]); return 0; }
        if (nargs == 0) {
            py_diag(c, "PYFR004", py_cur(c)->line, py_cur(c)->col,
                    "range() needs at least 1 argument");
            return 0;
        }
        char *A, *B, *S;
        if (nargs == 1) { A = strdup("0"); B = args[0]; S = strdup("1"); free(args[1]); free(args[2]); }
        else if (nargs == 2) { A = args[0]; B = args[1]; S = strdup("1"); free(args[2]); }
        else { A = args[0]; B = args[1]; S = args[2]; }
        long long step = 0;
        if (!py_range_step_literal(S, &step)) {
            py_diag(c, "PYFR004", py_cur(c)->line, py_cur(c)->col,
                    "range() step must be a non-zero integer literal in the "
                    "python frontend v" PY_FRONTEND_VERSION);
            free(A); free(B); free(S);
            return 0;
        }
        if (step == 0) {
            py_diag(c, "PYFR004", py_cur(c)->line, py_cur(c)->col,
                    "range() step cannot be zero");
            free(A); free(B); free(S);
            return 0;
        }
        const char* cmp = step > 0 ? "<" : ">";
        sb_addf(c->out, "for ");
        sb_addn(c->out, var.start, var.len);
        sb_addf(c->out, " = %s; %.*s %s %s; %.*s += %s",
                A, (int)var.len, var.start, cmp, B, (int)var.len, var.start, S);
        free(A); free(B); free(S);
        if (!py_expect_op(c, ":")) return 0;
        py_open_block(c);
        if (!py_parse_suite(c, depth + 1)) return 0;
        py_close_block(c);
        return 1;
    }
    /* general for-in: arrays and maps (strings error at runtime; documented) */
    sb_addf(c->out, "for ");
    sb_addn(c->out, var.start, var.len);
    sb_addf(c->out, " in ");
    if (!py_parse_expr(c, depth + 1)) return 0;
    if (!py_expect_op(c, ":")) return 0;
    py_open_block(c);
    if (!py_parse_suite(c, depth + 1)) return 0;
    py_close_block(c);
    return 1;
}

/* Assignment / expression statement. Targets: IDENT, IDENT[expr].
 * Lookahead rewinds the token cursor when a '[' turns out to be an
 * expression (e.g. `d["k"] + 1` as an expression statement). */
static int py_parse_expr_stmt(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (py_is(c, PT_IDENT)) {
        PyTok id = *py_cur(c);
        PyTok* nx = py_peek_tok(c);
        int is_aug = 0;
        const char* augop = NULL;
        if (nx->type == PT_OP) {
            static const char* const augs[] = { "+=", "-=", "*=", "/=", "%=", "//=", "**=", NULL };
            for (int i = 0; augs[i]; i++) {
                if (nx->len == strlen(augs[i]) && memcmp(nx->start, augs[i], nx->len) == 0) {
                    is_aug = 1;
                    augop = augs[i];
                    break;
                }
            }
        }
        int is_plain = nx->type == PT_OP && nx->len == 1 && nx->start[0] == '=';

        /* try index-target lookahead: IDENT [ ... ] then = or augop */
        if (!is_aug && !is_plain && nx->type == PT_OP && nx->len == 1 &&
            nx->start[0] == '[') {
            int save_p = c->p;
            py_bump(c); /* IDENT -> [ */
            py_bump(c); /* [ -> first index token */
            char* idxexpr = py_capture(c, depth + 1, py_parse_expr);
            if (idxexpr && py_is_op(c, "]")) {
                py_bump(c); /* ] */
                int idx_plain = py_is_op(c, "=");
                PyTok* after = py_cur(c);
                int idx_aug = 0;
                const char* iaugop = NULL;
                if (after->type == PT_OP) {
                    static const char* const augs2[] = {
                        "+=", "-=", "*=", "/=", "%=", "//=", "**=", NULL
                    };
                    for (int i = 0; augs2[i]; i++) {
                        if (after->len == strlen(augs2[i]) &&
                            memcmp(after->start, augs2[i], after->len) == 0) {
                            idx_aug = 1;
                            iaugop = augs2[i];
                            break;
                        }
                    }
                }
                if (idx_aug && (strcmp(iaugop, "//=") == 0 ||
                                strcmp(iaugop, "**=") == 0)) {
                    py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                            "augmented '%s' on an index target is not supported "
                            "by the python frontend v" PY_FRONTEND_VERSION,
                            iaugop);
                    free(idxexpr);
                    return 0;
                }
                if (idx_plain || idx_aug) {
                    /* confirmed index assignment */
                    sb_addn(c->out, id.start, id.len);
                    sb_addf(c->out, "[%s]", idxexpr);
                    free(idxexpr);
                    py_bump(c); /* = or augop */
                    if (idx_plain) {
                        sb_addf(c->out, " = ");
                        if (!py_parse_expr(c, depth + 1)) return 0;
                        return 1;
                    }
                    /* augmented on index target: x[i] op= e → x[i] = x[i] op e
                     * (target evaluated twice; documented) */
                    sb_addf(c->out, " = %.*s[%s] %s ",
                            (int)id.len, id.start, idxexpr, iaugop);
                    free(idxexpr);
                    if (!py_parse_expr(c, depth + 1)) return 0;
                    return 1;
                }
            }
            /* not an assignment: rewind and treat as expression */
            free(idxexpr);
            c->p = save_p;
        } else if (is_aug || is_plain) {
            if (py_peek_tok(c)->type == PT_OP && py_peek_tok(c)->len == 1 &&
                py_peek_tok(c)->start[0] == '.') {
                py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                        "attribute assignment (x.y = ...) is not supported by "
                        "the python frontend v" PY_FRONTEND_VERSION);
                return 0;
            }
            py_bump(c); /* identifier */
            sb_addn(c->out, id.start, id.len);
            if (is_plain) {
                py_bump(c); /* = */
                sb_addf(c->out, " = ");
                if (!py_parse_expr(c, depth + 1)) return 0;
                if (py_is_op(c, "=")) {
                    py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                            "chained assignment (a = b = c) is not supported by "
                            "the python frontend v" PY_FRONTEND_VERSION);
                    return 0;
                }
                return 1;
            }
            /* augmented assignment on a variable */
            py_bump(c); /* augop */
            if (strcmp(augop, "+=") == 0 || strcmp(augop, "-=") == 0 ||
                strcmp(augop, "*=") == 0 || strcmp(augop, "/=") == 0 ||
                strcmp(augop, "%=") == 0) {
                sb_addf(c->out, " %s ", augop);
                if (!py_parse_expr(c, depth + 1)) return 0;
                return 1;
            }
            if (strcmp(augop, "**=") == 0) {
                /* x **= y  →  x = x ** y */
                sb_addf(c->out, " = %.*s ** ", (int)id.len, id.start);
                if (!py_parse_expr(c, depth + 1)) return 0;
                return 1;
            }
            /* //= : x = math.floor(float(x) / float(y)) */
            char* rhs = py_capture(c, depth + 1, py_parse_expr);
            PY_FAIL(c);
            c->used_math = 1;
            sb_addf(c->out, " = math.floor(float(%.*s) / float(%s))",
                    (int)id.len, id.start, rhs);
            free(rhs);
            return 1;
        }
        /* fall through: expression statement */
    }
    if (!py_parse_expr(c, depth + 1)) return 0;
    if (py_is_op(c, "=")) {
        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                "assignment targets must be a variable or a variable index "
                "(x = ... or x[i] = ...) in the python frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    return 1;
}

static int py_parse_statement(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (depth > PY_MAX_DEPTH) {
        py_diag(c, "PYFR003", py_cur(c)->line, py_cur(c)->col, "nesting too deep");
        return 0;
    }
    PyTok* t = py_cur(c);
    switch (t->type) {
        case PT_KW_DEF:    return py_parse_def(c, depth);
        case PT_KW_IF:     return py_parse_if(c, depth);
        case PT_KW_WHILE:  return py_parse_while(c, depth);
        case PT_KW_FOR:    return py_parse_for(c, depth);
        case PT_KW_BREAK:
            py_nl(c);
            sb_addf(c->out, "break");
            c->body_emitted = 1;
            py_bump(c);
            return 1;
        case PT_KW_CONTINUE:
            py_nl(c);
            sb_addf(c->out, "continue");
            c->body_emitted = 1;
            py_bump(c);
            return 1;
        case PT_KW_RETURN: {
            py_nl(c);
            py_bump(c);
            c->body_emitted = 1;
            if (py_end_of_line(c)) {
                sb_addf(c->out, "return");
                return 1;
            }
            sb_addf(c->out, "return ");
            return py_parse_expr(c, depth + 1);
        }
        case PT_KW_PASS:
            /* emits nothing; empty suites get a `null` filler */
            py_bump(c);
            return 1;
        case PT_KW_RESERVED:
            py_nl(c);
            py_diag(c, "PYFR001", t->line, t->col,
                    "python keyword '%.*s' is not supported by the python "
                    "frontend v" PY_FRONTEND_VERSION " (classes, try/except, "
                    "with, lambda, import, yield, match, global, ... are "
                    "outside the v0.1 subset)", (int)t->len, t->start);
            return 0;
        case PT_NEWLINE:
            py_bump(c);
            return 1;
        case PT_DEDENT:
        case PT_EOF:
            return 1;
        default:
            py_nl(c);
            c->body_emitted = 1;
            return py_parse_expr_stmt(c, depth);
    }
}

/* ---------------- expressions ---------------- */

static int py_parse_atom(PyCtx* c, int depth);
static int py_parse_postfix(PyCtx* c, int depth);

/* ---------------- atom: literals, names, calls ---------------- */

static void py_emit_escaped_string(PyCtx* c, const char* s) {
    sb_addf(c->out, "\"");
    for (const char* p = s; *p; p++) {
        switch (*p) {
            case '"':  sb_addf(c->out, "\\\""); break;
            case '\\': sb_addf(c->out, "\\\\"); break;
            case '\n': sb_addf(c->out, "\\n"); break;
            case '\t': sb_addf(c->out, "\\t"); break;
            case '\r': sb_addf(c->out, "\\r"); break;
            default:   sb_addn(c->out, p, 1); break;
        }
    }
    sb_addf(c->out, "\"");
}

/* Known python builtins that have no equivalent and are rejected. */
static int py_rejected_builtin(const char* s, size_t n) {
    static const char* const names[] = {
        "input", "open", "sorted", "list", "dict", "set", "tuple",
        "map", "filter", "zip", "enumerate", "type", "isinstance",
        "repr", "format", "hex", "bin", "oct", "id", "any", "all",
        "super", "getattr", "setattr", "hasattr", "callable", "vars",
        "dir", "exec", "eval", "compile", "reversed", "iter", "next",
        "bytes", "bytearray", "frozenset", "globals", "locals",
        "exit", "quit", "help", "print", "len", "str", "sum", "chr",
        "range", NULL
    };
    for (int i = 0; names[i]; i++) {
        if (strlen(names[i]) == n && memcmp(s, names[i], n) == 0) return 1;
    }
    return 0;
}

/* Passthrough builtins that exist in Mozhi with equivalent-or-documented
 * semantics. Returns required arity range via out params (0 = any >= min). */
static int py_passthrough_builtin(const char* s, size_t n,
                                  int* min_args, int* max_args) {
    static const struct { const char* w; int lo, hi; } b[] = {
        { "abs", 1, 1 }, { "min", 1, -1 }, { "max", 1, -1 },
        { "round", 1, 2 }, { "sqrt", 1, 1 }, { "floor", 1, 1 },
        { "ceil", 1, 1 }, { "pow", 2, 2 }, { "exp", 1, 1 },
        { "log", 1, 1 }, { "ln", 1, 1 }, { "sin", 1, 1 }, { "cos", 1, 1 },
        { "tan", 1, 1 }, { "asin", 1, 1 }, { "acos", 1, 1 },
        { "atan", 1, 1 }, { NULL, 0, 0 }
    };
    for (int i = 0; b[i].w; i++) {
        if (strlen(b[i].w) == n && memcmp(s, b[i].w, n) == 0) {
            *min_args = b[i].lo;
            *max_args = b[i].hi;
            return 1;
        }
    }
    return 0;
}

/* Call parsing for a bare-name callee. On entry cur = name, peek = '('.
 * The callee prefix is emitted BEFORE the arguments are parsed (arguments
 * stream directly into the output); suffixes close the call. */
static int py_parse_call_named(PyCtx* c, int depth, PyTok name) {
    const char* nm = name.start;
    size_t nlen = name.len;
    enum {
        C_DEFAULT, C_PRINT, C_LEN, C_STR, C_SUM, C_RANGE,
        C_INT, C_FLOAT, C_CHR, C_ORD
    } cls = C_DEFAULT;
    if (nlen == 5 && memcmp(nm, "print", 5) == 0) cls = C_PRINT;
    else if (nlen == 3 && memcmp(nm, "len", 3) == 0) cls = C_LEN;
    else if (nlen == 3 && memcmp(nm, "str", 3) == 0) cls = C_STR;
    else if (nlen == 3 && memcmp(nm, "sum", 3) == 0) cls = C_SUM;
    else if (nlen == 5 && memcmp(nm, "range", 5) == 0) cls = C_RANGE;
    else if (nlen == 3 && memcmp(nm, "int", 3) == 0) cls = C_INT;
    else if (nlen == 5 && memcmp(nm, "float", 5) == 0) cls = C_FLOAT;
    else if (nlen == 3 && memcmp(nm, "chr", 3) == 0) cls = C_CHR;
    else if (nlen == 3 && memcmp(nm, "ord", 3) == 0) cls = C_ORD;

    if (cls == C_RANGE) {
        py_diag(c, "PYFR004", name.line, name.col,
                "range() is only supported as a for-loop iterable in the "
                "python frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    if (cls == C_DEFAULT && py_rejected_builtin(nm, nlen)) {
        py_diag(c, "PYFR001", name.line, name.col,
                "python builtin '%.*s' is not available in the conversion "
                "subset (frontend v" PY_FRONTEND_VERSION ")", (int)nlen, nm);
        return 0;
    }

    /* passthrough arity bounds (checked after argument parsing) */
    int lo = 0, hi = 0;
    int has_arity = 0;
    if (cls == C_DEFAULT) has_arity = py_passthrough_builtin(nm, nlen, &lo, &hi);

    /* emit callee prefix */
    switch (cls) {
        case C_PRINT: sb_addf(c->out, "echo("); break;
        case C_LEN:   sb_addf(c->out, "("); break;
        case C_STR:   sb_addf(c->out, "string("); break;
        case C_SUM:
            c->used_math = 1;
            sb_addf(c->out, "math.sum(");
            break;
        case C_INT:
        case C_FLOAT:
        case C_ORD:
            sb_addn(c->out, nm, nlen);
            sb_addf(c->out, "(");
            break;
        case C_CHR:   sb_addf(c->out, "char("); break;
        default:
            sb_addn(c->out, nm, nlen);
            sb_addf(c->out, "(");
            break;
    }

    py_bump(c); /* move off the callee name */
    if (!py_expect_op(c, "(")) return 0;
    int nargs = 0;
    if (!py_is_op(c, ")")) {
        for (;;) {
            PY_FAIL(c);
            nargs++;
            if (py_is(c, PT_IDENT) && py_peek_tok(c)->type == PT_OP &&
                py_peek_tok(c)->len == 1 && py_peek_tok(c)->start[0] == '=') {
                py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                        "keyword arguments are not supported by the python "
                        "frontend v" PY_FRONTEND_VERSION);
                return 0;
            }
            if (py_is_op(c, "*")) {
                py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                        "star-args in calls are not supported by the python "
                        "frontend v" PY_FRONTEND_VERSION);
                return 0;
            }
            if (!py_parse_expr(c, depth + 1)) return 0;
            if (py_is_op(c, ",")) { py_bump(c); sb_addf(c->out, ", "); continue; }
            break;
        }
    }
    if (!py_expect_op(c, ")")) return 0;

    /* suffix */
    if (cls == C_LEN) sb_addf(c->out, ").len()");
    else sb_addf(c->out, ")");

    /* arity diagnostics (failure discards the whole conversion) */
    if (cls == C_PRINT) {
        if (nargs > 1) {
            py_diag(c, "PYFR004", name.line, name.col,
                    "print() with multiple arguments is not supported by the "
                    "python frontend v" PY_FRONTEND_VERSION
                    " (convert to a single string with + concatenation)");
            return 0;
        }
        return 1;
    }
    if ((cls == C_LEN || cls == C_STR || cls == C_SUM || cls == C_INT ||
         cls == C_FLOAT || cls == C_CHR || cls == C_ORD) && nargs != 1) {
        py_diag(c, "PYFR004", name.line, name.col,
                "%.*s() takes exactly 1 argument (%d given)",
                (int)nlen, nm, nargs);
        return 0;
    }
    if (has_arity && (nargs < lo || (hi >= 0 && nargs > hi))) {
        py_diag(c, "PYFR004", name.line, name.col,
                "'%.*s' called with %d arguments (expected %s)", (int)nlen, nm,
                nargs, hi == lo ? "1" : (hi == 2 && lo == 1 ? "1 or 2" : "at least 1"));
        return 0;
    }
    return 1;
}

static int py_parse_atom(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (depth > PY_MAX_DEPTH) {
        py_diag(c, "PYFR003", py_cur(c)->line, py_cur(c)->col, "expression nesting too deep");
        return 0;
    }
    PyTok* t = py_cur(c);
    switch (t->type) {
        case PT_INT:
            sb_addn(c->out, t->start, t->len);
            py_bump(c);
            return 1;
        case PT_FLOAT:
            sb_addn(c->out, t->start, t->len);
            py_bump(c);
            return 1;
        case PT_STRING:
            py_emit_escaped_string(c, t->text);
            py_bump(c);
            return 1;
        case PT_KW_TRUE:
            sb_addf(c->out, "true");
            py_bump(c);
            return 1;
        case PT_KW_FALSE:
            sb_addf(c->out, "false");
            py_bump(c);
            return 1;
        case PT_KW_NONE:
            sb_addf(c->out, "null");
            py_bump(c);
            return 1;
        case PT_IDENT: {
            PyTok name = *t;
            if (py_peek_tok(c)->type == PT_OP && py_peek_tok(c)->len == 1 &&
                py_peek_tok(c)->start[0] == '(') {
                if (!py_parse_call_named(c, depth, name)) return 0;
                return 1;
            }
            sb_addn(c->out, t->start, t->len);
            py_bump(c);
            return 1;
        }
        case PT_KW_RESERVED:
            py_diag(c, "PYFR001", t->line, t->col,
                    "python construct '%.*s' is not supported by the python "
                    "frontend v" PY_FRONTEND_VERSION, (int)t->len, t->start);
            return 0;
        case PT_KW_IN:
            py_diag(c, "PYFR001", t->line, t->col,
                    "membership operator 'in' is not supported by the python "
                    "frontend v" PY_FRONTEND_VERSION " (use for-in loops)");
            return 0;
        case PT_OP: {
            char op0 = t->start[0];
            if (t->len == 1 && op0 == '(') {
                py_bump(c);
                if (py_is_op(c, ")")) {
                    py_diag(c, "PYFR001", t->line, t->col,
                            "tuple literals are not supported by the python "
                            "frontend v" PY_FRONTEND_VERSION);
                    return 0;
                }
                sb_addf(c->out, "(");
                if (!py_parse_expr(c, depth + 1)) return 0;
                if (py_is_op(c, ",")) {
                    py_diag(c, "PYFR001", t->line, t->col,
                            "tuple literals are not supported by the python "
                            "frontend v" PY_FRONTEND_VERSION);
                    return 0;
                }
                if (!py_expect_op(c, ")")) return 0;
                sb_addf(c->out, ")");
                return 1;
            }
            if (t->len == 1 && op0 == '[') {
                py_bump(c);
                sb_addf(c->out, "[");
                if (!py_is_op(c, "]")) {
                    for (;;) {
                        PY_FAIL(c);
                        if (!py_parse_expr(c, depth + 1)) return 0;
                        if (py_is_op(c, ",")) {
                            py_bump(c);
                            sb_addf(c->out, ", ");
                            if (py_is_op(c, "]")) break; /* trailing comma */
                            continue;
                        }
                        break;
                    }
                }
                if (!py_expect_op(c, "]")) return 0;
                sb_addf(c->out, "]");
                return 1;
            }
            if (t->len == 1 && op0 == '{') {
                py_bump(c);
                sb_addf(c->out, "{");
                if (py_is_op(c, ",")) {
                    py_diag(c, "PYFR001", t->line, t->col,
                            "set literals are not supported by the python "
                            "frontend v" PY_FRONTEND_VERSION " (use a list)");
                    return 0;
                }
                if (!py_is_op(c, "}")) {
                    for (;;) {
                        PY_FAIL(c);
                        if (!py_parse_expr(c, depth + 1)) return 0;
                        if (py_is_op(c, ",") || py_is_op(c, "}")) {
                            py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                                    "set literals are not supported by the python "
                                    "frontend v" PY_FRONTEND_VERSION " (use a list)");
                            return 0;
                        }
                        if (!py_expect_op(c, ":")) return 0;
                        sb_addf(c->out, ": ");
                        if (!py_parse_expr(c, depth + 1)) return 0;
                        if (py_is_op(c, ",")) {
                            py_bump(c);
                            sb_addf(c->out, ", ");
                            if (py_is_op(c, "}")) break; /* trailing comma */
                            continue;
                        }
                        break;
                    }
                }
                if (!py_expect_op(c, "}")) return 0;
                sb_addf(c->out, "}");
                return 1;
            }
            py_diag(c, "PYFR002", t->line, t->col,
                    "unexpected token '%.*s' in expression", (int)t->len, t->start);
            return 0;
        }
        default:
            py_diag(c, "PYFR002", t->line, t->col,
                    "unexpected token %s in expression", PT_NAME[t->type]);
            return 0;
    }
}

static int py_parse_postfix(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (!py_parse_atom(c, depth)) return 0;
    for (;;) {
        PY_FAIL(c);
        if (py_is_op(c, ".")) {
            py_bump(c);
            if (!py_is(c, PT_IDENT)) {
                py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                        "expected attribute name after '.'");
                return 0;
            }
            sb_addf(c->out, ".");
            sb_addn(c->out, py_cur(c)->start, py_cur(c)->len);
            py_bump(c);
            continue;
        }
        if (py_is_op(c, "[")) {
            py_bump(c);
            sb_addf(c->out, "[");
            if (!py_parse_expr(c, depth + 1)) return 0;
            if (py_is_op(c, ":")) {
                py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                        "slice expressions are not supported by the python "
                        "frontend v" PY_FRONTEND_VERSION);
                return 0;
            }
            if (!py_expect_op(c, "]")) return 0;
            sb_addf(c->out, "]");
            continue;
        }
        if (py_is_op(c, "(")) {
            /* call on a non-bare-name primary (e.g. method call or chained call) */
            py_bump(c);
            sb_addf(c->out, "(");
            if (!py_is_op(c, ")")) {
                for (;;) {
                    PY_FAIL(c);
                    if (py_is(c, PT_IDENT) && py_peek_tok(c)->type == PT_OP &&
                        py_peek_tok(c)->len == 1 && py_peek_tok(c)->start[0] == '=') {
                        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                                "keyword arguments are not supported by the python "
                                "frontend v" PY_FRONTEND_VERSION);
                        return 0;
                    }
                    if (py_is_op(c, "*")) {
                        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                                "star-args in calls are not supported by the python "
                                "frontend v" PY_FRONTEND_VERSION);
                        return 0;
                    }
                    if (!py_parse_expr(c, depth + 1)) return 0;
                    if (py_is_op(c, ",")) { py_bump(c); sb_addf(c->out, ", "); continue; }
                    break;
                }
            }
            if (!py_expect_op(c, ")")) return 0;
            sb_addf(c->out, ")");
            continue;
        }
        break;
    }
    return 1;
}

static int py_parse_power(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (!py_parse_postfix(c, depth)) return 0;
    if (py_is_op(c, "**")) {
        py_bump(c);
        sb_addf(c->out, " ** ");
        if (!py_parse_unary(c, depth + 1)) return 0; /* right-assoc, unary rhs */
    }
    return 1;
}

static int py_parse_unary(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (py_is_op(c, "-")) {
        py_bump(c);
        sb_addf(c->out, "-");
        return py_parse_unary(c, depth + 1);
    }
    if (py_is_op(c, "+")) {
        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                "unary '+' is not supported by the python frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    if (py_is_op(c, "~")) {
        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                "bitwise operators are not supported by the python frontend v" PY_FRONTEND_VERSION);
        return 0;
    }
    return py_parse_power(c, depth);
}

static int py_parse_term(PyCtx* c, int depth) {
    PY_FAIL(c);
    char* left = py_capture(c, depth, py_parse_unary);
    PY_FAIL(c);
    for (;;) {
        PY_FAIL(c);
        if (py_is_op(c, "*") || py_is_op(c, "/")) {
            const char* op = py_is_op(c, "*") ? " * " : " / ";
            py_bump(c);
            char* right = py_capture(c, depth, py_parse_unary);
            PY_FAIL(c);
            size_t need = strlen(left) + strlen(right) + 8;
            char* joined = (char*)malloc(need);
            if (!joined) { free(left); free(right); return 0; }
            snprintf(joined, need, "%s%s%s", left, op, right);
            free(left);
            left = joined;
            free(right);
            continue;
        }
        if (py_is_op(c, "//")) {
            py_bump(c);
            char* right = py_capture(c, depth, py_parse_unary);
            PY_FAIL(c);
            c->used_math = 1;
            size_t need = strlen(left) + strlen(right) + 48;
            char* joined = (char*)malloc(need);
            if (!joined) { free(left); free(right); return 0; }
            snprintf(joined, need, "math.floor(float(%s) / float(%s))", left, right);
            free(left);
            left = joined;
            free(right);
            continue;
        }
        if (py_is_op(c, "%")) {
            py_bump(c);
            char* right = py_capture(c, depth, py_parse_unary);
            PY_FAIL(c);
            size_t need = strlen(left) + 3 * strlen(right) + 32;
            char* joined = (char*)malloc(need);
            if (!joined) { free(left); free(right); return 0; }
            /* python floored modulo reproduced from Mozhi's C-style modulo */
            snprintf(joined, need, "((%s %% %s) + %s) %% %s", left, right, right, right);
            free(left);
            left = joined;
            free(right);
            continue;
        }
        break;
    }
    sb_addf(c->out, "%s", left);
    free(left);
    return 1;
}

static int py_parse_add(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (!py_parse_term(c, depth)) return 0;
    for (;;) {
        PY_FAIL(c);
        if (py_is_op(c, "+") || py_is_op(c, "-")) {
            const char* op = py_is_op(c, "+") ? " + " : " - ";
            py_bump(c);
            sb_addf(c->out, "%s", op);
            if (!py_parse_term(c, depth + 1)) return 0;
            continue;
        }
        break;
    }
    return 1;
}

static int py_is_comparison_op(PyCtx* c) {
    static const char* const ops[] = { "==", "!=", "<=", ">=", "<", ">", NULL };
    for (int i = 0; ops[i]; i++) {
        PyTok* t = py_cur(c);
        if (t->type == PT_OP && t->len == strlen(ops[i]) &&
            memcmp(t->start, ops[i], t->len) == 0) return 1;
    }
    return 0;
}

static int py_parse_comparison(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (!py_parse_add(c, depth)) return 0;
    if (py_is(c, PT_KW_IN)) {
        py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                "membership operator 'in' is not supported by the python "
                "frontend v" PY_FRONTEND_VERSION " (use for-in loops)");
        return 0;
    }
    if (py_is_comparison_op(c)) {
        PyTok* t = py_cur(c);
        sb_addf(c->out, " %.*s ", (int)t->len, t->start);
        py_bump(c);
        if (!py_parse_add(c, depth + 1)) return 0;
        if (py_is_comparison_op(c)) {
            py_diag(c, "PYFR001", py_cur(c)->line, py_cur(c)->col,
                    "chained comparisons (a < b < c) are not supported by the "
                    "python frontend v" PY_FRONTEND_VERSION " (split with 'and')");
            return 0;
        }
    }
    return 1;
}

static int py_parse_not(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (py_is(c, PT_KW_NOT)) {
        py_bump(c);
        sb_addf(c->out, "not ");
        return py_parse_not(c, depth + 1);
    }
    return py_parse_comparison(c, depth);
}

static int py_parse_and(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (!py_parse_not(c, depth)) return 0;
    while (py_is(c, PT_KW_AND)) {
        py_bump(c);
        sb_addf(c->out, " and ");
        if (!py_parse_not(c, depth + 1)) return 0;
    }
    return 1;
}

static int py_parse_expr(PyCtx* c, int depth) {
    PY_FAIL(c);
    if (!py_parse_and(c, depth)) return 0;
    while (py_is(c, PT_KW_OR)) {
        py_bump(c);
        sb_addf(c->out, " or ");
        if (!py_parse_and(c, depth + 1)) return 0;
    }
    return 1;
}

/* ---------------- program + public API ---------------- */

static int py_parse_program(PyCtx* c, int depth) {
    PY_FAIL(c);
    while (!py_is(c, PT_EOF)) {
        PY_FAIL(c);
        if (py_is(c, PT_NEWLINE)) { py_bump(c); continue; }
        if (py_is(c, PT_DEDENT)) { py_bump(c); continue; }
        PyTokType stype = py_cur(c)->type;
        if (!py_parse_statement(c, depth + 1)) return 0;
        PY_FAIL(c);
        while (py_is_op(c, ";")) py_bump(c); /* statement separator */
        if (py_is(c, PT_NEWLINE)) { py_bump(c); continue; }
        /* block statements (def/if/while/for) end with a DEDENT consumed
         * by their suite — the next token already begins a new logical
         * line, so no line-end token is required after them */
        if (stype == PT_KW_DEF || stype == PT_KW_IF || stype == PT_KW_WHILE ||
            stype == PT_KW_FOR) continue;
        if (py_is(c, PT_EOF) || py_is(c, PT_DEDENT)) continue;
        py_diag(c, "PYFR002", py_cur(c)->line, py_cur(c)->col,
                "expected end of line, found %s", PT_NAME[py_cur(c)->type]);
        return 0;
    }
    return 1;
}

char* py_frontend_convert(const char* source, size_t len, PyDiagList* diags) {
    if (diags) memset(diags, 0, sizeof(*diags));
    PyCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = source;
    ctx.len = len;
    ctx.line = 1;
    ctx.col = 1;
    ctx.line_start = 1;
    ctx.indents[0] = 0;
    ctx.diags = diags;

    if (len > PY_MAX_SOURCE_BYTES) {
        py_diag(&ctx, "PYFR003", 1, 1,
                "source exceeds the size limit (%d bytes per file)", PY_MAX_SOURCE_BYTES);
        return NULL;
    }

    SB out = {0};
    SB body = {0};

    if (!py_tokenize(&ctx)) {
        free(ctx.toks);
        return NULL;
    }
    ctx.out = &body;
    int ok = py_parse_program(&ctx, 0);
    ctx.out = NULL;
    free(ctx.toks);
    if (!ok || ctx.failed) {
        free(body.buf);
        return NULL;
    }

    sb_addf(&out, "# Converted from Python by the mozhi python frontend v%s.\n",
            PY_FRONTEND_VERSION);
    sb_addf(&out, "# Supported subset and semantic notes: docs/UNIVERSAL_IMPORT.md\n");
    if (ctx.used_math) sb_addf(&out, "import math\n");
    if (body.buf && body.len > 0) {
        sb_addn(&out, body.buf, body.len);
        sb_addf(&out, "\n");
    }
    free(body.buf);
    if (!out.buf) out.buf = strdup("");
    return out.buf;
}

/* ---------------- frontend registry ---------------- */

int mz_frontend_available(const char* lang) {
    return lang != NULL && strcmp(lang, "python") == 0;
}

const char* mz_frontend_version(const char* lang) {
    return mz_frontend_available(lang) ? PY_FRONTEND_VERSION : NULL;
}

char* mz_frontend_convert(const char* lang, const char* source, size_t len,
                          PyDiagList* diags) {
    if (mz_frontend_available(lang)) return py_frontend_convert(source, len, diags);
    if (diags) {
        memset(diags, 0, sizeof(*diags));
        diags->count = 1;
        diags->total = 1;
        snprintf(diags->items[0].code, sizeof(diags->items[0].code), "MZFR001");
        diags->items[0].line = 1;
        diags->items[0].col = 1;
        snprintf(diags->items[0].message, sizeof(diags->items[0].message),
                 "language frontend '%s' is not implemented in this build "
                 "(implemented: python v%s) — see docs/UNIVERSAL_IMPORT.md",
                 lang ? lang : "(null)", PY_FRONTEND_VERSION);
    }
    return NULL;
}

