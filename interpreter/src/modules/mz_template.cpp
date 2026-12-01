/*
 * mz_template.cpp — native HTML template engine (no PHP/Python/JS involved).
 *
 * Syntax:
 *   {{ expr }}                    escaped interpolation (default)
 *   {{{ expr }}}                  raw interpolation (opt-in)
 *   {{ expr | filter }}           filters: upper, lower, trim, length,
 *                                 default(v), safe, json, escape
 *   {% if %} {% elif %} {% else %} {% endif %}
 *   {% for name in expr %} ... {% endfor %}   arrays: elements; maps: keys;
 *                                 `loop` = {index, first, last}
 *   {% include "partial.html" %}  relative to the views root
 *   {% extends "base.html" %} + {% block name %} ... {% endblock %}
 *   {% set name = expr %}         template-local variable
 *   {# comment #}                 stripped from output
 *
 * Safety model:
 *  - Expressions are a tiny evaluator over the passed context: literals,
 *    dotted paths, indexing, comparison/logic/arithmetic operators, and a
 *    fixed set of filters. There are NO function calls and NO host access —
 *    an untrusted template cannot execute arbitrary code.
 *  - All {{ }} output is HTML-escaped by default; use |safe or {{{ }}} to
 *    opt out explicitly.
 *  - Missing variables render as empty (strict mode: render error).
 *  - Template paths resolve inside the views root only (traversal rejected).
 *  - Parsed templates are cached in memory keyed by path + mtime.
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "mz_modules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#include <sys/stat.h>
#include <math.h>

#define TPL_MAX_DEPTH 48

/* ================= node model ================= */

typedef enum {
    T_CONTAINER,   /* anonymous container (root / if body / for body / block) */
    T_TEXT,
    T_VAR,         /* {{ expr }} escaped */
    T_RAWVAR,      /* {{{ expr }}} unescaped */
    T_IF,
    T_FOR,
    T_INCLUDE,
    T_BLOCK,
    T_SET,
} TplNodeType;

typedef struct TplNode {
    TplNodeType type;
    char* text;              /* T_TEXT; expression for VAR/RAWVAR/FOR/SET/IF */
    char* name;              /* block name / loop var / include path / set name */
    struct TplNode** children;
    int child_count;
    struct TplNode* else_body;      /* T_IF */
    char** elif_conds;              /* T_IF elif expression sources */
    struct TplNode** elif_bodies;
    int elif_count;
    struct TplNode* body;           /* T_FOR body container */
    char* extends_path;             /* set on root when {% extends %} present */
    int line;
} TplNode;

static TplNode* node_new(TplNodeType type, int line) {
    TplNode* n = static_cast<TplNode*>(calloc(1, sizeof(TplNode)));
    n->type = type;
    n->line = line;
    return n;
}

static void node_free(TplNode* n) {
    if (!n) return;
    free(n->text);
    free(n->name);
    free(n->extends_path);
    for (int i = 0; i < n->child_count; i++) node_free(n->children[i]);
    free(n->children);
    node_free(n->else_body);
    for (int i = 0; i < n->elif_count; i++) {
        free(n->elif_conds[i]);
        node_free(n->elif_bodies[i]);
    }
    free(n->elif_conds);
    free(n->elif_bodies);
    free(n);
}

static void node_add_child(TplNode* parent, TplNode* child) {
    parent->children = static_cast<TplNode**>(realloc(parent->children, sizeof(TplNode*) * (size_t)(parent->child_count + 1)));
    parent->children[parent->child_count++] = child;
}

/* ================= template cache ================= */

#define TPL_CACHE_SIZE 32

typedef struct {
    char path[PATH_MAX];
    long mtime;
    TplNode* tree;
    int used;
} TplCacheEntry;

static TplCacheEntry g_tpl_cache[TPL_CACHE_SIZE];
static int g_tpl_cache_next = 0;
static int g_tpl_strict = 0;

void mz_template_set_strict(int strict) { g_tpl_strict = strict; }

static TplNode* cache_lookup(const char* path, long mtime) {
    for (int i = 0; i < TPL_CACHE_SIZE; i++) {
        TplCacheEntry* e = &g_tpl_cache[i];
        if (e->used && strcmp(e->path, path) == 0 && e->mtime == mtime) return e->tree;
    }
    return NULL;
}

static void cache_store(const char* path, long mtime, TplNode* tree) {
    TplCacheEntry* e = &g_tpl_cache[g_tpl_cache_next];
    g_tpl_cache_next = (g_tpl_cache_next + 1) % TPL_CACHE_SIZE;
    if (e->used) node_free(e->tree);
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->mtime = mtime;
    e->tree = tree;
    e->used = 1;
}

/* ================= output buffer ================= */

typedef struct {
    char* buf;
    size_t len;
    size_t cap;
} Out;

static void out_putn(Out* out, const char* s, size_t n) {
    if (out->len + n + 1 > out->cap) {
        while (out->len + n + 1 > out->cap) out->cap = out->cap < 128 ? 256 : out->cap * 2;
        out->buf = static_cast<char*>(realloc(out->buf, out->cap));
    }
    memcpy(out->buf + out->len, s, n);
    out->len += n;
    out->buf[out->len] = 0;
}

static void out_put(Out* out, const char* s) { out_putn(out, s, strlen(s)); }

/* ================= expression evaluation (SAFE mini-language) ================= */

typedef struct {
    Object** maps;      /* context stack: data map, then loop frames */
    int depth;
    char err[256];
} EvalCtx;

static Object* eval_expr(const char* src, EvalCtx* ctx);   /* owned; NULL + ctx->err */

static void ctx_set_err(EvalCtx* ctx, const char* msg) {
    if (!ctx->err[0]) snprintf(ctx->err, sizeof(ctx->err), "%s", msg);
}

static Object* ctx_lookup(EvalCtx* ctx, const char* name) {
    for (int i = ctx->depth - 1; i >= 0; i--) {
        Object* v = map_get(ctx->maps[i], name);
        if (v) return v;
    }
    return NULL;
}

/* ---------- tokenizer ---------- */

typedef enum { ETOK_END, ETOK_NUM, ETOK_STR, ETOK_IDENT, ETOK_OP } ETokType;

typedef struct {
    ETokType type;
    char text[256];
} ETok;

typedef struct {
    const char* src;
    size_t pos;
    ETok cur;
} ELexer;

static void etok_next(ELexer* lx) {
    while (lx->src[lx->pos] == ' ' || lx->src[lx->pos] == '\t' ||
           lx->src[lx->pos] == '\n' || lx->src[lx->pos] == '\r') lx->pos++;
    char c = lx->src[lx->pos];
    if (c == 0) { lx->cur.type = ETOK_END; lx->cur.text[0] = 0; return; }
    if (isdigit((unsigned char)c) || (c == '.' && isdigit((unsigned char)lx->src[lx->pos + 1]))) {
        lx->cur.type = ETOK_NUM;
        int i = 0;
        while ((isdigit((unsigned char)lx->src[lx->pos]) || lx->src[lx->pos] == '.') && i < 62) {
            lx->cur.text[i++] = lx->src[lx->pos++];
        }
        lx->cur.text[i] = 0;
        return;
    }
    if (c == '"' || c == '\'') {
        char quote = c;
        lx->pos++;
        lx->cur.type = ETOK_STR;
        int i = 0;
        while (lx->src[lx->pos] && lx->src[lx->pos] != quote) {
            char ch = lx->src[lx->pos];
            if (ch == '\\' && lx->src[lx->pos + 1]) {
                char e = lx->src[lx->pos + 1];
                ch = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
                lx->pos += 2;
            } else {
                lx->pos++;
            }
            if (i < 250) lx->cur.text[i++] = ch;
        }
        if (lx->src[lx->pos] != quote) { lx->cur.type = ETOK_END; return; }  /* lexer leniency */
        lx->pos++;
        lx->cur.text[i] = 0;
        return;
    }
    if (isalpha((unsigned char)c) || c == '_') {
        lx->cur.type = ETOK_IDENT;
        int i = 0;
        while ((isalnum((unsigned char)lx->src[lx->pos]) || lx->src[lx->pos] == '_') && i < 250) {
            lx->cur.text[i++] = lx->src[lx->pos++];
        }
        lx->cur.text[i] = 0;
        return;
    }
    lx->cur.type = ETOK_OP;
    int two = lx->src[lx->pos + 1] != 0;
    const char* two_ops[] = { "==", "!=", "<=", ">=", "&&", "||" };
    for (int i = 0; i < 6; i++) {
        if (two && strncmp(lx->src + lx->pos, two_ops[i], 2) == 0) {
            strcpy(lx->cur.text, two_ops[i]);
            lx->pos += 2;
            return;
        }
    }
    lx->cur.text[0] = c;
    lx->cur.text[1] = 0;
    lx->pos++;
}

/* ---------- parser ---------- */

typedef struct {
    ELexer lx;
    EvalCtx* ctx;
    char err[256];
} EParser;

static Object* ep_pipe(EParser* p);
static Object* ep_primary(EParser* p);

static void ep_err(EParser* p, const char* msg) {
    if (!p->err[0]) snprintf(p->err, sizeof(p->err), "%s", msg);
}

static Object* truthy_obj(Object* v) {
    int t = 0;
    if (!v || v->type == OBJ_NULL) t = 0;
    else if (v->type == OBJ_BOOLEAN) t = v->as.bool_val;
    else if (v->type == OBJ_INT) t = v->as.int_val != 0;
    else if (v->type == OBJ_FLOAT) t = v->as.float_val != 0;
    else if (v->type == OBJ_STRING) t = strlen(v->as.string_val) > 0;
    else t = 1;
    return object_boolean_new(t);
}

static int objects_equal(Object* a, Object* b) {
    if (!a || !b) return a == b;
    if (a->type == OBJ_INT && b->type == OBJ_FLOAT) return (double)a->as.int_val == b->as.float_val;
    if (a->type == OBJ_FLOAT && b->type == OBJ_INT) return a->as.float_val == (double)b->as.int_val;
    if (a->type != b->type) return 0;
    switch (a->type) {
        case OBJ_NULL: return 1;
        case OBJ_BOOLEAN: return a->as.bool_val == b->as.bool_val;
        case OBJ_INT: return a->as.int_val == b->as.int_val;
        case OBJ_FLOAT: return a->as.float_val == b->as.float_val;
        case OBJ_STRING: return strcmp(a->as.string_val, b->as.string_val) == 0;
        default: return a == b;
    }
}

/* Resolve "a.b[0].c" against the context stack. Returns owned value or NULL. */
static Object* resolve_path(EParser* p, const char* path) {
    char work[512];
    snprintf(work, sizeof(work), "%s", path);
    char* segs[32];
    int nseg = 0;
    char* start = work;
    /* split on '.' keeping [..] attached to previous segment */
    segs[nseg++] = start;
    for (char* c = work; *c && nseg < 32; c++) {
        if (*c == '.') { *c = 0; segs[nseg++] = c + 1; }
    }
    Object* cur = ctx_lookup(p->ctx, segs[0]);
    if (!cur) {
        if (g_tpl_strict) {
            char msg[256];
            snprintf(msg, sizeof(msg), "template: undefined variable '%s'", segs[0]);
            ep_err(p, msg);
            return NULL;
        }
        return object_null_new();
    }
    for (int i = 1; i < nseg; i++) {
        char* seg = segs[i];
        char key[128];
        char* bracket = strchr(seg, '[');
        size_t klen = bracket ? (size_t)(bracket - seg) : strlen(seg);
        if (klen >= sizeof(key)) klen = sizeof(key) - 1;
        memcpy(key, seg, klen);
        key[klen] = 0;
        if (key[0]) {
            if (cur->type != OBJ_MAP) {
                if (g_tpl_strict) { ep_err(p, "template: field access on non-map"); return NULL; }
                return object_null_new();
            }
            Object* v = map_get(cur, key);
            if (!v) {
                if (g_tpl_strict) {
                    char msg[256];
                    snprintf(msg, sizeof(msg), "template: undefined variable '%s'", key);
                    ep_err(p, msg);
                    return NULL;
                }
                return object_null_new();
            }
            cur = v;
        }
        /* process any [index] chains in this segment */
        while (bracket) {
            char* close = strchr(bracket, ']');
            if (!close) { ep_err(p, "template: missing ']'"); return NULL; }
            char idx[64];
            size_t ilen = (size_t)(close - bracket - 1);
            if (ilen >= sizeof(idx)) ilen = sizeof(idx) - 1;
            memcpy(idx, bracket + 1, ilen);
            idx[ilen] = 0;
            if (idx[0] == '"' || idx[0] == '\'') {
                char key2[64];
                size_t l2 = strlen(idx);
                if (l2 >= 2 && (idx[l2 - 1] == idx[0])) { idx[l2 - 1] = 0; }
                snprintf(key2, sizeof(key2), "%s", idx + 1);
                if (cur->type != OBJ_MAP) {
                    if (g_tpl_strict) { ep_err(p, "template: string index on non-map"); return NULL; }
                    return object_null_new();
                }
                Object* v = map_get(cur, key2);
                if (!v) {
                    if (g_tpl_strict) { ep_err(p, "template: missing key"); return NULL; }
                    return object_null_new();
                }
                cur = v;
            } else {
                int i2 = atoi(idx);
                if (cur->type != OBJ_ARRAY) {
                    if (g_tpl_strict) { ep_err(p, "template: numeric index on non-array"); return NULL; }
                    return object_null_new();
                }
                if (i2 < 0 || i2 >= cur->as.array.count) {
                    if (g_tpl_strict) { ep_err(p, "template: array index out of bounds"); return NULL; }
                    return object_null_new();
                }
                cur = cur->as.array.elements[i2];
            }
            bracket = (close[1] == '[') ? close + 1 : NULL;
        }
    }
    return object_clone(cur);
}

static Object* ep_primary(EParser* p) {
    ETok* t = &p->lx.cur;
    if (t->type == ETOK_NUM) {
        Object* v;
        if (strchr(t->text, '.')) v = object_float_new(strtod(t->text, NULL));
        else {
            long long x = strtoll(t->text, NULL, 10);
            if (x > 2147483647LL || x < -2147483648LL) v = object_float_new((double)x);
            else v = object_int_new((int)x);
        }
        etok_next(&p->lx);
        return v;
    }
    if (t->type == ETOK_STR) {
        Object* v = object_string_new(t->text);
        etok_next(&p->lx);
        return v;
    }
    if (t->type == ETOK_IDENT) {
        if (strcmp(t->text, "true") == 0) { etok_next(&p->lx); return object_boolean_new(1); }
        if (strcmp(t->text, "false") == 0) { etok_next(&p->lx); return object_boolean_new(0); }
        if (strcmp(t->text, "null") == 0 || strcmp(t->text, "none") == 0) {
            etok_next(&p->lx);
            return object_null_new();
        }
        if (strcmp(t->text, "not") == 0) {
            etok_next(&p->lx);
            Object* v = ep_pipe(p);
            if (!v) return NULL;
            Object* tv = truthy_obj(v);
            object_free(v);
            tv->as.bool_val = !tv->as.bool_val;
            return tv;
        }
        /* variable path — collect full path text: ident(.ident|[idx])*  */
        char path[512];
        snprintf(path, sizeof(path), "%s", t->text);
        etok_next(&p->lx);
        while (p->lx.cur.type == ETOK_OP &&
               (strcmp(p->lx.cur.text, ".") == 0 || strcmp(p->lx.cur.text, "[") == 0)) {
            if (strcmp(p->lx.cur.text, ".") == 0) {
                etok_next(&p->lx);
                if (p->lx.cur.type != ETOK_IDENT) { ep_err(p, "expected name after '.'"); return NULL; }
                size_t len = strlen(path);
                snprintf(path + len, sizeof(path) - len, ".%s", p->lx.cur.text);
                etok_next(&p->lx);
            } else {
                etok_next(&p->lx);
                if (p->lx.cur.type != ETOK_NUM && p->lx.cur.type != ETOK_STR) {
                    ep_err(p, "expected index inside [ ]");
                    return NULL;
                }
                size_t len = strlen(path);
                snprintf(path + len, sizeof(path) - len, "[%s]", p->lx.cur.text);
                etok_next(&p->lx);
                if (!(p->lx.cur.type == ETOK_OP && strcmp(p->lx.cur.text, "]") == 0)) {
                    ep_err(p, "expected ']'");
                    return NULL;
                }
                etok_next(&p->lx);
            }
        }
        return resolve_path(p, path);
    }
    if (t->type == ETOK_OP && strcmp(t->text, "(") == 0) {
        etok_next(&p->lx);
        Object* v = ep_pipe(p);
        if (!v) return NULL;
        if (!(p->lx.cur.type == ETOK_OP && strcmp(p->lx.cur.text, ")") == 0)) {
            object_free(v);
            ep_err(p, "expected ')'");
            return NULL;
        }
        etok_next(&p->lx);
        return v;
    }
    if (t->type == ETOK_OP && strcmp(t->text, "-") == 0) {
        etok_next(&p->lx);
        Object* v = ep_pipe(p);
        if (!v) return NULL;
        /* Non-mutating negate: v may be a shared (ref-counted) object. */
        if (v->type == OBJ_INT) {
            Object* r = object_int_new(-v->as.int_val);
            object_free(v);
            return r;
        }
        if (v->type == OBJ_FLOAT) {
            Object* r = object_float_new(-v->as.float_val);
            object_free(v);
            return r;
        }
        object_free(v);
        ep_err(p, "cannot negate non-number");
        return NULL;
    }
    ep_err(p, "unexpected token in template expression");
    return NULL;
}

static Object* ep_binary_num(EParser* p, const char* op, Object* a, Object* b) {
    if ((a->type != OBJ_INT && a->type != OBJ_FLOAT) || (b->type != OBJ_INT && b->type != OBJ_FLOAT)) {
        ep_err(p, "arithmetic requires numbers");
        return NULL;
    }
    if ((strcmp(op, "/") == 0 || strcmp(op, "%") == 0)) {
        double y = b->type == OBJ_INT ? (double)b->as.int_val : b->as.float_val;
        if (y == 0) { ep_err(p, "division by zero in template"); return NULL; }
        double x = a->type == OBJ_INT ? (double)a->as.int_val : a->as.float_val;
        return object_float_new(strcmp(op, "/") == 0 ? x / y : fmod(x, y));
    }
    if (a->type == OBJ_INT && b->type == OBJ_INT) {
        long long x = a->as.int_val, y = b->as.int_val;
        return object_int_new((int)(op[0] == '-' ? x - y : x * y));
    }
    double x = a->type == OBJ_INT ? (double)a->as.int_val : a->as.float_val;
    double y = b->type == OBJ_INT ? (double)b->as.int_val : b->as.float_val;
    return object_float_new(op[0] == '-' ? x - y : x * y);
}

static Object* ep_apply(EParser* p, const char* op, Object* a, Object* b) {
    Object* r = NULL;
    if (strcmp(op, "==") == 0) r = object_boolean_new(objects_equal(a, b));
    else if (strcmp(op, "!=") == 0) r = object_boolean_new(!objects_equal(a, b));
    else if (strcmp(op, "&&") == 0 || strcmp(op, "and") == 0) {
        Object* ta = truthy_obj(a);
        Object* tb = truthy_obj(b);
        r = object_boolean_new(ta->as.bool_val && tb->as.bool_val);
        object_free(ta); object_free(tb);
    }
    else if (strcmp(op, "||") == 0 || strcmp(op, "or") == 0) {
        Object* ta = truthy_obj(a);
        Object* tb = truthy_obj(b);
        r = object_boolean_new(ta->as.bool_val || tb->as.bool_val);
        object_free(ta); object_free(tb);
    }
    else if (strcmp(op, "+") == 0) {
        if (a->type == OBJ_STRING && b->type == OBJ_STRING) {
            char* cat = static_cast<char*>(malloc(strlen(a->as.string_val) + strlen(b->as.string_val) + 1));
            strcpy(cat, a->as.string_val);
            strcat(cat, b->as.string_val);
            r = object_string_new(cat);
            free(cat);
        } else if (a->type == OBJ_STRING || b->type == OBJ_STRING) {
            char* sa = object_to_display_string(a);
            char* sb = object_to_display_string(b);
            char* cat = static_cast<char*>(malloc(strlen(sa) + strlen(sb) + 1));
            strcpy(cat, sa);
            strcat(cat, sb);
            r = object_string_new(cat);
            free(cat); free(sa); free(sb);
        } else if (a->type == OBJ_INT && b->type == OBJ_INT) {
            r = object_int_new(a->as.int_val + b->as.int_val);
        } else {
            double x = a->type == OBJ_INT ? (double)a->as.int_val : a->as.float_val;
            double y = b->type == OBJ_INT ? (double)b->as.int_val : b->as.float_val;
            r = object_float_new(x + y);
        }
    }
    else if (strcmp(op, "-") == 0 || strcmp(op, "*") == 0 || strcmp(op, "/") == 0 || strcmp(op, "%") == 0) {
        r = ep_binary_num(p, op, a, b);
    }
    else if (strcmp(op, "<") == 0 || strcmp(op, ">") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0) {
        if (a->type == OBJ_STRING && b->type == OBJ_STRING) {
            int c = strcmp(a->as.string_val, b->as.string_val);
            r = object_boolean_new(strcmp(op, "<") == 0 ? c < 0 : strcmp(op, ">") == 0 ? c > 0 :
                                   strcmp(op, "<=") == 0 ? c <= 0 : c >= 0);
        } else if ((a->type == OBJ_INT || a->type == OBJ_FLOAT) && (b->type == OBJ_INT || b->type == OBJ_FLOAT)) {
            double x = a->type == OBJ_INT ? (double)a->as.int_val : a->as.float_val;
            double y = b->type == OBJ_INT ? (double)b->as.int_val : b->as.float_val;
            r = object_boolean_new(strcmp(op, "<") == 0 ? x < y : strcmp(op, ">") == 0 ? x > y :
                                   strcmp(op, "<=") == 0 ? x <= y : x >= y);
        } else {
            ep_err(p, "comparison requires two numbers or two strings");
        }
    }
    return r;
}

static Object* ep_mul(EParser* p);
static Object* ep_add(EParser* p);
static Object* ep_cmp(EParser* p);
static Object* ep_and(EParser* p);
static Object* ep_or(EParser* p);

static Object* ep_mul(EParser* p) {
    Object* left = ep_primary(p);
    if (!left) return NULL;
    while (p->lx.cur.type == ETOK_OP &&
           (strcmp(p->lx.cur.text, "*") == 0 || strcmp(p->lx.cur.text, "/") == 0 ||
            strcmp(p->lx.cur.text, "%") == 0)) {
        char op[2];
        strcpy(op, p->lx.cur.text);
        etok_next(&p->lx);
        Object* right = ep_primary(p);
        if (!right) { object_free(left); return NULL; }
        Object* r = ep_apply(p, op, left, right);
        object_free(left); object_free(right);
        if (!r) return NULL;
        left = r;
    }
    return left;
}

static Object* ep_add(EParser* p) {
    Object* left = ep_mul(p);
    if (!left) return NULL;
    while (p->lx.cur.type == ETOK_OP &&
           (strcmp(p->lx.cur.text, "+") == 0 || strcmp(p->lx.cur.text, "-") == 0)) {
        char op[2];
        strcpy(op, p->lx.cur.text);
        etok_next(&p->lx);
        Object* right = ep_mul(p);
        if (!right) { object_free(left); return NULL; }
        Object* r = ep_apply(p, op, left, right);
        object_free(left); object_free(right);
        if (!r) return NULL;
        left = r;
    }
    return left;
}

static Object* ep_cmp(EParser* p) {
    Object* left = ep_add(p);
    if (!left) return NULL;
    while (p->lx.cur.type == ETOK_OP &&
           (strcmp(p->lx.cur.text, "==") == 0 || strcmp(p->lx.cur.text, "!=") == 0 ||
            strcmp(p->lx.cur.text, "<") == 0 || strcmp(p->lx.cur.text, ">") == 0 ||
            strcmp(p->lx.cur.text, "<=") == 0 || strcmp(p->lx.cur.text, ">=") == 0)) {
        char op[4];
        strcpy(op, p->lx.cur.text);
        etok_next(&p->lx);
        Object* right = ep_add(p);
        if (!right) { object_free(left); return NULL; }
        Object* r = ep_apply(p, op, left, right);
        object_free(left); object_free(right);
        if (!r) return NULL;
        left = r;
    }
    return left;
}

static Object* ep_and(EParser* p) {
    Object* left = ep_cmp(p);
    if (!left) return NULL;
    while ((p->lx.cur.type == ETOK_OP && strcmp(p->lx.cur.text, "&&") == 0) ||
           (p->lx.cur.type == ETOK_IDENT && strcmp(p->lx.cur.text, "and") == 0)) {
        char op[4];
        strcpy(op, p->lx.cur.text[0] == '&' ? "&&" : "and");
        etok_next(&p->lx);
        Object* right = ep_cmp(p);
        if (!right) { object_free(left); return NULL; }
        Object* r = ep_apply(p, op, left, right);
        object_free(left); object_free(right);
        if (!r) return NULL;
        left = r;
    }
    return left;
}

static Object* ep_or(EParser* p) {
    Object* left = ep_and(p);
    if (!left) return NULL;
    while ((p->lx.cur.type == ETOK_OP && strcmp(p->lx.cur.text, "||") == 0) ||
           (p->lx.cur.type == ETOK_IDENT && strcmp(p->lx.cur.text, "or") == 0)) {
        char op[4];
        strcpy(op, p->lx.cur.text[0] == '|' ? "||" : "or");
        etok_next(&p->lx);
        Object* right = ep_and(p);
        if (!right) { object_free(left); return NULL; }
        Object* r = ep_apply(p, op, left, right);
        object_free(left); object_free(right);
        if (!r) return NULL;
        left = r;
    }
    return left;
}

static Object* ep_pipe(EParser* p) {
    Object* value = ep_or(p);
    if (!value) return NULL;
    while (p->lx.cur.type == ETOK_OP && strcmp(p->lx.cur.text, "|") == 0) {
        etok_next(&p->lx);
        if (p->lx.cur.type != ETOK_IDENT) {
            object_free(value);
            ep_err(p, "expected filter name after '|'");
            return NULL;
        }
        char filter[64];
        snprintf(filter, sizeof(filter), "%s", p->lx.cur.text);
        etok_next(&p->lx);
        Object* farg = NULL;
        if (p->lx.cur.type == ETOK_OP && strcmp(p->lx.cur.text, "(") == 0) {
            etok_next(&p->lx);
            farg = ep_or(p);
            if (!farg) { object_free(value); return NULL; }
            if (!(p->lx.cur.type == ETOK_OP && strcmp(p->lx.cur.text, ")") == 0)) {
                object_free(value); object_free(farg);
                ep_err(p, "expected ')' after filter argument");
                return NULL;
            }
            etok_next(&p->lx);
        }

        Object* next = NULL;
        if (strcmp(filter, "upper") == 0) {
            char* s = object_to_display_string(value);
            for (char* c = s; *c; c++) *c = (char)toupper((unsigned char)*c);
            next = object_string_new(s);
            free(s);
        } else if (strcmp(filter, "lower") == 0) {
            char* s = object_to_display_string(value);
            for (char* c = s; *c; c++) *c = (char)tolower((unsigned char)*c);
            next = object_string_new(s);
            free(s);
        } else if (strcmp(filter, "trim") == 0) {
            char* s = object_to_display_string(value);
            char* start = s;
            while (*start && isspace((unsigned char)*start)) start++;
            char* end = start + strlen(start);
            while (end > start && isspace((unsigned char)end[-1])) end--;
            *end = 0;
            next = object_string_new(start);
            free(s);
        } else if (strcmp(filter, "length") == 0) {
            if (value->type == OBJ_ARRAY) next = object_int_new(value->as.array.count);
            else if (value->type == OBJ_MAP) next = object_int_new(value->as.map.count);
            else if (value->type == OBJ_STRING) next = object_int_new((int)strlen(value->as.string_val));
            else ep_err(p, "length: value has no length");
        } else if (strcmp(filter, "default") == 0) {
            int empty = (value->type == OBJ_NULL) ||
                        (value->type == OBJ_STRING && strlen(value->as.string_val) == 0);
            next = empty ? (farg ? object_clone(farg) : object_null_new()) : object_clone(value);
        } else if (strcmp(filter, "escape") == 0) {
            char* s = object_to_display_string(value);
            next = object_string_new(s);
            free(s);
        } else if (strcmp(filter, "json") == 0) {
            char jerr[256];
            char* s = mz_json_stringify(value, jerr, sizeof(jerr));
            if (!s) ep_err(p, jerr);
            else next = object_string_new(s);
        } else if (strcmp(filter, "safe") == 0) {
            next = object_clone(value);   /* rawness handled by render walker */
        } else {
            char msg[128];
            snprintf(msg, sizeof(msg), "template: unknown filter '%s'", filter);
            ep_err(p, msg);
        }
        object_free(value);
        object_free(farg);
        if (!next) return NULL;
        value = next;
    }
    return value;
}

Object* eval_expr(const char* src, EvalCtx* ctx) {
    EParser p;
    memset(&p, 0, sizeof(p));
    p.lx.src = src;
    p.lx.pos = 0;
    p.ctx = ctx;
    etok_next(&p.lx);
    Object* v = ep_pipe(&p);
    if (!v) {
        ctx_set_err(ctx, p.err[0] ? p.err : "template: expression error");
        return NULL;
    }
    if (p.lx.cur.type != ETOK_END) {
        object_free(v);
        ctx_set_err(ctx, "template: unexpected trailing tokens in expression");
        return NULL;
    }
    return v;
}

/* ================= template parser ================= */

typedef enum { TAG_VAR, TAG_RAWVAR, TAG_STMT, TAG_COMMENT } TagKind;

typedef struct {
    const char* src;
    size_t pos;
    int line;
    char err[512];
    char extends_path[512];
    int has_extends;
    char last_stmt[128];      /* keyword of last consumed stop-tag */
    char last_stmt_rest[512]; /* rest of last consumed stop-tag (elif condition) */
} TplParser;

/* Find next tag from p->pos. Advances p->pos to tag start. */
static long find_tag(TplParser* p, TagKind* kind, size_t* tag_start, size_t* tag_end) {
    size_t len = strlen(p->src);
    size_t i = p->pos;
    while (i < len) {
        if (p->src[i] == '\n') p->line++;
        if (p->src[i] == '{' && i + 1 < len) {
            if (p->src[i + 1] == '{' && i + 2 < len && p->src[i + 2] == '{') {
                const char* close = strstr(p->src + i + 3, "}}}");
                if (!close) return -1;
                *tag_start = i;
                *tag_end = (size_t)(close - p->src) + 3;
                *kind = TAG_RAWVAR;
                p->pos = i;
                return (long)i;
            }
            if (p->src[i + 1] == '{') {
                const char* close = strstr(p->src + i + 2, "}}");
                if (!close) return -1;
                *tag_start = i;
                *tag_end = (size_t)(close - p->src) + 2;
                *kind = TAG_VAR;
                p->pos = i;
                return (long)i;
            }
            if (p->src[i + 1] == '%') {
                const char* close = strstr(p->src + i + 2, "%}");
                if (!close) return -1;
                *tag_start = i;
                *tag_end = (size_t)(close - p->src) + 2;
                *kind = TAG_STMT;
                p->pos = i;
                return (long)i;
            }
            if (p->src[i + 1] == '#') {
                const char* close = strstr(p->src + i + 2, "#}");
                if (!close) return -1;
                *tag_start = i;
                *tag_end = (size_t)(close - p->src) + 2;
                *kind = TAG_COMMENT;
                p->pos = i;
                return (long)i;
            }
        }
        i++;
    }
    p->pos = i;
    return -1;
}

static void split_stmt(const char* body, char* keyword, size_t ksize, char* rest, size_t rsize) {
    size_t i = 0;
    while (body[i] && isspace((unsigned char)body[i])) i++;
    size_t k = 0;
    while (body[i] && !isspace((unsigned char)body[i]) && k < ksize - 1) keyword[k++] = body[i++];
    keyword[k] = 0;
    while (body[i] && isspace((unsigned char)body[i])) i++;
    size_t r = 0;
    while (body[i] && r < rsize - 1) rest[r++] = body[i++];
    rest[r] = 0;
}

static int extract_quoted(const char* s, char* out, size_t outsize) {
    const char* q = strchr(s, '"');
    const char* qa = strchr(s, '\'');
    if (!q || (qa && qa < q)) q = qa;
    if (!q) return 0;
    char close = *q;
    const char* q2 = strchr(q + 1, close);
    if (!q2) return 0;
    size_t n = (size_t)(q2 - q - 1);
    if (n >= outsize) n = outsize - 1;
    memcpy(out, q + 1, n);
    out[n] = 0;
    return 1;
}

static int parse_nodes(TplParser* p, TplNode* parent, const char** stop_tags, char* stop_found, size_t stop_size);

/* Parse an {% if %} chain: body nodes + elif/else branches */
static int parse_if_chain(TplParser* p, TplNode* ifn) {
    const char* stops[] = { "endif", "elif", "else", NULL };
    char stop[32];
    if (!parse_nodes(p, ifn, stops, stop, sizeof(stop))) return 0;
    while (strcmp(stop, "elif") == 0) {
        /* last_stmt_rest holds the elif condition */
        ifn->elif_conds = static_cast<char**>(realloc(ifn->elif_conds, sizeof(char*) * (size_t)(ifn->elif_count + 1)));
        ifn->elif_conds[ifn->elif_count] = strdup(p->last_stmt_rest);
        TplNode* body = node_new(T_CONTAINER, 0);
        ifn->elif_bodies = static_cast<TplNode**>(realloc(ifn->elif_bodies, sizeof(TplNode*) * (size_t)(ifn->elif_count + 1)));
        ifn->elif_bodies[ifn->elif_count] = body;
        ifn->elif_count++;
        if (!parse_nodes(p, body, stops, stop, sizeof(stop))) return 0;
    }
    if (strcmp(stop, "else") == 0) {
        TplNode* body = node_new(T_CONTAINER, 0);
        ifn->else_body = body;
        const char* stops2[] = { "endif", NULL };
        char stop2[32];
        if (!parse_nodes(p, body, stops2, stop2, sizeof(stop2))) return 0;
        if (strcmp(stop2, "endif") != 0) {
            snprintf(p->err, sizeof(p->err), "template line %d: unexpected %%%s after else", ifn->line, stop2);
            return 0;
        }
    }
    return 1;
}

static int parse_nodes(TplParser* p, TplNode* parent, const char** stop_tags, char* stop_found, size_t stop_size) {
    stop_found[0] = 0;
    size_t len = strlen(p->src);

    while (1) {
        TagKind kind;
        size_t tag_start, tag_end;
        int line_before = p->line;
        size_t scan_start = p->pos;
        long found = find_tag(p, &kind, &tag_start, &tag_end);
        if (found < 0) {
            if (stop_tags && stop_tags[0]) {
                snprintf(p->err, sizeof(p->err), "template: missing %%%s before end of file", stop_tags[0]);
                return 0;
            }
            /* remaining text */
            if (scan_start < len) {
                TplNode* text = node_new(T_TEXT, line_before);
                text->text = static_cast<char*>(malloc(len - scan_start + 1));
                memcpy(text->text, p->src + scan_start, len - scan_start);
                text->text[len - scan_start] = 0;
                node_add_child(parent, text);
            }
            p->pos = len;
            return 1;
        }
        /* text before the tag */
        if (tag_start > scan_start) {
            TplNode* text = node_new(T_TEXT, line_before);
            size_t tlen = tag_start - scan_start;
            text->text = static_cast<char*>(malloc(tlen + 1));
            memcpy(text->text, p->src + scan_start, tlen);
            text->text[tlen] = 0;
            node_add_child(parent, text);
        }
        p->pos = tag_end;

        if (kind == TAG_COMMENT) continue;

        if (kind == TAG_VAR || kind == TAG_RAWVAR) {
            size_t inner_start = kind == TAG_VAR ? tag_start + 2 : tag_start + 3;
            size_t inner_end = kind == TAG_VAR ? tag_end - 2 : tag_end - 3;
            while (inner_start < inner_end && isspace((unsigned char)p->src[inner_start])) inner_start++;
            while (inner_end > inner_start && isspace((unsigned char)p->src[inner_end - 1])) inner_end--;
            TplNode* var = node_new(kind == TAG_VAR ? T_VAR : T_RAWVAR, line_before);
            var->text = static_cast<char*>(malloc(inner_end - inner_start + 1));
            memcpy(var->text, p->src + inner_start, inner_end - inner_start);
            var->text[inner_end - inner_start] = 0;
            node_add_child(parent, var);
            continue;
        }

        /* {% ... %} */
        size_t body_start = tag_start + 2;
        size_t body_end = tag_end - 2;
        char body[1024];
        size_t blen = body_end > body_start ? body_end - body_start : 0;
        if (blen >= sizeof(body)) blen = sizeof(body) - 1;
        memcpy(body, p->src + body_start, blen);
        body[blen] = 0;

        char keyword[64] = {0};
        char rest[512] = {0};
        split_stmt(body, keyword, sizeof(keyword), rest, sizeof(rest));

        for (int i = 0; stop_tags && stop_tags[i]; i++) {
            if (strcmp(keyword, stop_tags[i]) == 0) {
                snprintf(stop_found, stop_size, "%s", keyword);
                snprintf(p->last_stmt, sizeof(p->last_stmt), "%s", keyword);
                snprintf(p->last_stmt_rest, sizeof(p->last_stmt_rest), "%s", rest);
                return 1;
            }
        }

        if (strcmp(keyword, "if") == 0) {
            if (!rest[0]) {
                snprintf(p->err, sizeof(p->err), "template line %d: if requires a condition", line_before);
                return 0;
            }
            TplNode* ifn = node_new(T_IF, line_before);
            ifn->text = strdup(rest);
            if (!parse_if_chain(p, ifn)) { node_free(ifn); return 0; }
            node_add_child(parent, ifn);
        } else if (strcmp(keyword, "for") == 0) {
            const char* inpos = strstr(rest, " in ");
            if (!inpos) {
                snprintf(p->err, sizeof(p->err), "template line %d: for requires 'for name in expr'", line_before);
                return 0;
            }
            char varname[128];
            size_t vn = (size_t)(inpos - rest);
            if (vn >= sizeof(varname)) vn = sizeof(varname) - 1;
            memcpy(varname, rest, vn);
            varname[vn] = 0;
            /* trim */
            char clean_var[128];
            size_t a = 0, b = 0;
            while (varname[a] && isspace((unsigned char)varname[a])) a++;
            while (varname[a] && b < sizeof(clean_var) - 1) {
                if (isspace((unsigned char)varname[a])) break;
                clean_var[b++] = varname[a++];
            }
            clean_var[b] = 0;
            const char* expr = inpos + 4;
            while (*expr && isspace((unsigned char)*expr)) expr++;
            if (!clean_var[0] || !*expr) {
                snprintf(p->err, sizeof(p->err), "template line %d: invalid for statement", line_before);
                return 0;
            }
            TplNode* forn = node_new(T_FOR, line_before);
            forn->name = strdup(clean_var);
            forn->text = strdup(expr);
            TplNode* body_n = node_new(T_CONTAINER, 0);
            const char* stops[] = { "endfor", NULL };
            char stop[32];
            if (!parse_nodes(p, body_n, stops, stop, sizeof(stop))) {
                node_free(body_n); node_free(forn);
                return 0;
            }
            forn->body = body_n;
            node_add_child(parent, forn);
        } else if (strcmp(keyword, "include") == 0) {
            char path[512];
            if (!extract_quoted(rest, path, sizeof(path))) {
                snprintf(p->err, sizeof(p->err), "template line %d: include requires a quoted path", line_before);
                return 0;
            }
            TplNode* inc = node_new(T_INCLUDE, line_before);
            inc->name = strdup(path);
            node_add_child(parent, inc);
        } else if (strcmp(keyword, "block") == 0) {
            char blockname[128];
            size_t bn = 0;
            while (rest[bn] && !isspace((unsigned char)rest[bn]) && bn < sizeof(blockname) - 1) {
                blockname[bn] = rest[bn];
                bn++;
            }
            blockname[bn] = 0;
            if (!bn) {
                snprintf(p->err, sizeof(p->err), "template line %d: block requires a name", line_before);
                return 0;
            }
            TplNode* blk = node_new(T_BLOCK, line_before);
            blk->name = strdup(blockname);
            const char* stops[] = { "endblock", NULL };
            char stop[32];
            if (!parse_nodes(p, blk, stops, stop, sizeof(stop))) { node_free(blk); return 0; }
            node_add_child(parent, blk);
        } else if (strcmp(keyword, "set") == 0) {
            const char* eq = strchr(rest, '=');
            if (!eq) {
                snprintf(p->err, sizeof(p->err), "template line %d: set requires 'set name = expr'", line_before);
                return 0;
            }
            char clean[128];
            size_t a = 0, b = 0;
            while (rest[a] && isspace((unsigned char)rest[a])) a++;
            while (rest[a] && rest + a < eq && b < sizeof(clean) - 1) {
                if (isspace((unsigned char)rest[a])) break;
                clean[b++] = rest[a++];
            }
            clean[b] = 0;
            const char* expr = eq + 1;
            while (*expr && isspace((unsigned char)*expr)) expr++;
            if (!clean[0] || !*expr) {
                snprintf(p->err, sizeof(p->err), "template line %d: invalid set statement", line_before);
                return 0;
            }
            TplNode* set = node_new(T_SET, line_before);
            set->name = strdup(clean);
            set->text = strdup(expr);
            node_add_child(parent, set);
        } else if (strcmp(keyword, "extends") == 0) {
            char path[512];
            if (!extract_quoted(rest, path, sizeof(path))) {
                snprintf(p->err, sizeof(p->err), "template line %d: extends requires a quoted path", line_before);
                return 0;
            }
            snprintf(p->extends_path, sizeof(p->extends_path), "%s", path);
            p->has_extends = 1;
        } else {
            snprintf(p->err, sizeof(p->err), "template line %d: unknown tag '{%% %s %%}'", line_before, keyword);
            return 0;
        }
    }
}

static TplNode* parse_template_source(const char* source, char* errbuf, size_t errlen) {
    TplParser parser;
    memset(&parser, 0, sizeof(parser));
    parser.src = source;
    parser.pos = 0;
    parser.line = 1;

    TplNode* root = node_new(T_CONTAINER, 0);
    const char* stops[] = { NULL };
    char stop[32];
    if (!parse_nodes(&parser, root, stops, stop, sizeof(stop))) {
        snprintf(errbuf, errlen, "%s", parser.err[0] ? parser.err : "template parse error");
        node_free(root);
        return NULL;
    }
    if (parser.has_extends) {
        root->extends_path = strdup(parser.extends_path);
    }
    return root;
}

/* ================= renderer ================= */

typedef struct {
    const char* views_root;
    Out* out;
    int depth;
    /* extends support: child tree whose blocks override the parent's */
    const TplNode* child_tree;
} RenderCtx;

static int render_nodes(TplNode* const* nodes, int count, EvalCtx* ctx, RenderCtx* r, char* errbuf, size_t errlen);

static TplNode* find_block(const TplNode* tree, const char* name) {
    if (!tree) return NULL;
    for (int i = 0; i < tree->child_count; i++) {
        TplNode* n = tree->children[i];
        if (n->type == T_BLOCK && n->name && strcmp(n->name, name) == 0) return n;
        TplNode* deep = find_block(n, name);
        if (deep) return deep;
    }
    return NULL;
}

static int render_value(RenderCtx* r, Object* v, int raw) {
    char* s = object_to_display_string(v);
    if (raw) {
        out_put(r->out, s);
    } else {
        char* esc = mz_html_escape(s);
        out_put(r->out, esc);
        free(esc);
    }
    free(s);
    return 1;
}

static char* join_path(const char* root, const char* rel) {
    size_t n = strlen(root) + strlen(rel) + 2;
    char* p = static_cast<char*>(malloc(n));
    snprintf(p, n, "%s/%s", root, rel);
    return p;
}

static int template_path_ok(const char* rel) {
    if (!rel || !rel[0]) return 0;
    if (strstr(rel, "..")) return 0;
    if (rel[0] == '/') return 0;
    return 1;
}

static TplNode* load_template_tree(const char* views_root, const char* relpath, char* errbuf, size_t errlen);

static int render_nodes(TplNode* const* nodes, int count, EvalCtx* ctx, RenderCtx* r, char* errbuf, size_t errlen) {
    if (r->depth > TPL_MAX_DEPTH) {
        snprintf(errbuf, errlen, "template: maximum include depth exceeded");
        return 0;
    }
    for (int i = 0; i < count; i++) {
        TplNode* n = nodes[i];
        switch (n->type) {
            case T_CONTAINER:
                if (!render_nodes(n->children, n->child_count, ctx, r, errbuf, errlen)) return 0;
                break;
            case T_TEXT:
                out_putn(r->out, n->text, strlen(n->text));
                break;
            case T_VAR:
            case T_RAWVAR: {
                EvalCtx ectx;
                memset(&ectx, 0, sizeof(ectx));
                ectx.maps = ctx->maps;
                ectx.depth = ctx->depth;
                Object* v = eval_expr(n->text, &ectx);
                if (!v) {
                    snprintf(errbuf, errlen, "template line %d: %s", n->line, ectx.err);
                    return 0;
                }
                int raw = (n->type == T_RAWVAR) || (strstr(n->text, "|safe") != NULL);
                render_value(r, v, raw);
                object_free(v);
                break;
            }
            case T_IF: {
                EvalCtx ectx;
                memset(&ectx, 0, sizeof(ectx));
                ectx.maps = ctx->maps;
                ectx.depth = ctx->depth;
                Object* cond = eval_expr(n->text, &ectx);
                if (!cond) {
                    snprintf(errbuf, errlen, "template line %d: %s", n->line, ectx.err);
                    return 0;
                }
                Object* t = truthy_obj(cond);
                object_free(cond);
                int taken = t->as.bool_val;
                object_free(t);
                if (taken) {
                    if (!render_nodes(n->children, n->child_count, ctx, r, errbuf, errlen)) return 0;
                } else {
                    int done = 0;
                    for (int e = 0; e < n->elif_count && !done; e++) {
                        EvalCtx e2;
                        memset(&e2, 0, sizeof(e2));
                        e2.maps = ctx->maps;
                        e2.depth = ctx->depth;
                        Object* c2 = eval_expr(n->elif_conds[e], &e2);
                        if (!c2) {
                            snprintf(errbuf, errlen, "template line %d: %s", n->line, e2.err);
                            return 0;
                        }
                        Object* t2 = truthy_obj(c2);
                        object_free(c2);
                        done = t2->as.bool_val;
                        object_free(t2);
                        if (done) {
                            if (!render_nodes(n->elif_bodies[e]->children, n->elif_bodies[e]->child_count, ctx, r, errbuf, errlen)) return 0;
                        }
                    }
                    if (!done && n->else_body) {
                        if (!render_nodes(n->else_body->children, n->else_body->child_count, ctx, r, errbuf, errlen)) return 0;
                    }
                }
                break;
            }
            case T_FOR: {
                EvalCtx ectx;
                memset(&ectx, 0, sizeof(ectx));
                ectx.maps = ctx->maps;
                ectx.depth = ctx->depth;
                Object* list = eval_expr(n->text, &ectx);
                if (!list) {
                    snprintf(errbuf, errlen, "template line %d: %s", n->line, ectx.err);
                    return 0;
                }
                int cnt = 0;
                if (list->type == OBJ_ARRAY) cnt = list->as.array.count;
                else if (list->type == OBJ_MAP) cnt = list->as.map.count;

                for (int idx = 0; idx < cnt; idx++) {
                    Object* frame = object_map_new();
                    if (list->type == OBJ_ARRAY) {
                        map_set(frame, n->name, object_clone(list->as.array.elements[idx]));
                    } else {
                        map_set(frame, n->name, object_string_new(list->as.map.keys[idx]));
                    }
                    Object* loop = object_map_new();
                    map_set(loop, "index", object_int_new(idx + 1));
                    map_set(loop, "first", object_boolean_new(idx == 0));
                    map_set(loop, "last", object_boolean_new(idx == cnt - 1));
                    map_set(frame, "loop", loop);

                    Object** maps2 = static_cast<Object**>(malloc(sizeof(Object*) * (size_t)(ctx->depth + 1)));
                    if (ctx->depth > 0) memcpy(maps2, ctx->maps, sizeof(Object*) * (size_t)ctx->depth);
                    maps2[ctx->depth] = frame;
                    EvalCtx inner;
                    memset(&inner, 0, sizeof(inner));
                    inner.maps = maps2;
                    inner.depth = ctx->depth + 1;
                    RenderCtx r2 = *r;
                    r2.depth++;
                    int ok = render_nodes(n->body->children, n->body->child_count, &inner, &r2, errbuf, errlen);
                    free(maps2);
                    object_free(frame);
                    if (!ok) { object_free(list); return 0; }
                }
                object_free(list);
                break;
            }
            case T_INCLUDE: {
                if (!template_path_ok(n->name)) {
                    snprintf(errbuf, errlen, "template line %d: include path rejected: %s", n->line, n->name);
                    return 0;
                }
                TplNode* sub = load_template_tree(r->views_root, n->name, errbuf, errlen);
                if (!sub) return 0;
                /* an included template may itself extend a base */
                if (sub->extends_path) {
                    TplNode* base = load_template_tree(r->views_root, sub->extends_path, errbuf, errlen);
                    if (!base) return 0;
                    RenderCtx r2 = *r;
                    r2.depth++;
                    r2.child_tree = sub;
                    if (!render_nodes(base->children, base->child_count, ctx, &r2, errbuf, errlen)) return 0;
                } else {
                    RenderCtx r2 = *r;
                    r2.depth++;
                    if (!render_nodes(sub->children, sub->child_count, ctx, &r2, errbuf, errlen)) return 0;
                }
                break;
            }
            case T_BLOCK: {
                /* With extends: child block overrides; otherwise render inline */
                if (r->child_tree) {
                    TplNode* override_block = find_block(r->child_tree, n->name);
                    if (override_block) {
                        /* child blocks render in the child's own frame; the
                         * child root data map is the same context here */
                        RenderCtx r2 = *r;
                        r2.child_tree = NULL;   /* blocks don't recurse overrides */
                        r2.depth++;
                        if (!render_nodes(override_block->children, override_block->child_count, ctx, &r2, errbuf, errlen)) return 0;
                        break;
                    }
                }
                if (!render_nodes(n->children, n->child_count, ctx, r, errbuf, errlen)) return 0;
                break;
            }
            case T_SET: {
                EvalCtx ectx;
                memset(&ectx, 0, sizeof(ectx));
                ectx.maps = ctx->maps;
                ectx.depth = ctx->depth;
                Object* v = eval_expr(n->text, &ectx);
                if (!v) {
                    snprintf(errbuf, errlen, "template line %d: %s", n->line, ectx.err);
                    return 0;
                }
                map_set(ctx->maps[0], n->name, v);   /* takes ownership */
                break;
            }
        }
    }
    return 1;
}

/* ================= file loading ================= */

static char* read_whole_file(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = static_cast<char*>(malloc((size_t)size + 1));
    size_t rd = fread(buf, 1, (size_t)size, f);
    buf[rd] = 0;
    fclose(f);
    return buf;
}

static TplNode* load_template_tree(const char* views_root, const char* relpath, char* errbuf, size_t errlen) {
    if (!template_path_ok(relpath)) {
        snprintf(errbuf, errlen, "template: path rejected: %s", relpath ? relpath : "(empty)");
        return NULL;
    }
    char* full = join_path(views_root, relpath);
    struct stat st;
    if (stat(full, &st) != 0 || S_ISDIR(st.st_mode)) {
        snprintf(errbuf, errlen, "template: not found: %s", relpath);
        free(full);
        return NULL;
    }
    long mtime = (long)st.st_mtime;
    TplNode* cached = cache_lookup(full, mtime);
    if (cached) {
        free(full);
        return cached;
    }
    char* src = read_whole_file(full);
    free(full);
    if (!src) {
        snprintf(errbuf, errlen, "template: cannot read: %s", relpath);
        return NULL;
    }
    TplNode* tree = parse_template_source(src, errbuf, errlen);
    free(src);
    if (!tree) return NULL;
    /* cache the parsed tree keyed by absolute path + mtime */
    {
        char* full2 = join_path(views_root, relpath);
        struct stat st2;
        if (stat(full2, &st2) == 0) {
            cache_store(full2, (long)st2.st_mtime, tree);
        }
        free(full2);
    }
    return tree;
}

/* Render a loaded tree. Handles {% extends %}: load parent, render with
 * child overrides. Returns malloc'd output or NULL. */
static char* render_loaded_tree(TplNode* tree, const char* views_root, Object* data, char* errbuf, size_t errlen) {
    TplNode* render_target = tree;
    TplNode* child = NULL;
    if (tree->extends_path) {
        child = tree;
        render_target = load_template_tree(views_root, tree->extends_path, errbuf, errlen);
        if (!render_target) return NULL;
        if (render_target->extends_path) {
            snprintf(errbuf, errlen, "template: extends chains deeper than one level are not supported");
            return NULL;
        }
    }

    Out out = { NULL, 0, 0 };
    Object* data_map = data && data->type == OBJ_MAP ? data : object_map_new();
    Object* maps0[1] = { data_map };
    EvalCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.maps = maps0;
    ctx.depth = 1;

    RenderCtx r;
    memset(&r, 0, sizeof(r));
    r.views_root = views_root;
    r.out = &out;
    r.depth = 0;
    r.child_tree = child;

    int ok = render_nodes(render_target->children, render_target->child_count, &ctx, &r, errbuf, errlen);
    if (data_map != data) object_free(data_map);
    if (!ok) {
        free(out.buf);
        return NULL;
    }
    if (!out.buf) out.buf = strdup("");
    return out.buf;
}

/* ================= public API ================= */

char* mz_template_render_file(const char* views_root, const char* relpath, Object* data, char* errbuf, size_t errlen) {
    errbuf[0] = 0;
    if (!views_root || !views_root[0]) {
        snprintf(errbuf, errlen, "template: no views root configured");
        return NULL;
    }
    TplNode* tree = load_template_tree(views_root, relpath, errbuf, errlen);
    if (!tree) return NULL;
    return render_loaded_tree(tree, views_root, data, errbuf, errlen);
}

char* mz_template_render_string(const char* source, Object* data, char* errbuf, size_t errlen) {
    errbuf[0] = 0;
    if (!source) {
        snprintf(errbuf, errlen, "template: empty template source");
        return NULL;
    }
    TplNode* tree = parse_template_source(source, errbuf, errlen);
    if (!tree) return NULL;
    if (tree->extends_path) {
        snprintf(errbuf, errlen, "template: extends is not supported for inline templates");
        node_free(tree);
        return NULL;
    }
    Out out = { NULL, 0, 0 };
    Object* data_map = data && data->type == OBJ_MAP ? data : object_map_new();
    Object* maps0[1] = { data_map };
    EvalCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.maps = maps0;
    ctx.depth = 1;
    RenderCtx r;
    memset(&r, 0, sizeof(r));
    r.views_root = "";
    r.out = &out;
    r.depth = 0;
    r.child_tree = NULL;
    int ok = render_nodes(tree->children, tree->child_count, &ctx, &r, errbuf, errlen);
    node_free(tree);
    if (data_map != data) object_free(data_map);
    if (!ok) {
        free(out.buf);
        return NULL;
    }
    if (!out.buf) out.buf = strdup("");
    return out.buf;
}

/* Template module functions */

static Object* template_render_fn(Object* args) {
    const char* path = mz_arg_string(args, 0);
    if (!path) return mz_errorf("template.render(path, data): path must be a string");
    Object* data = mz_argc(args) >= 2 ? args->as.array.elements[1] : NULL;
    const char* root = getenv("MOZHI_VIEWS");
    if (!root || !root[0]) root = "views";
    char errbuf[1024];
    char* html = mz_template_render_file(root, path, data, errbuf, sizeof(errbuf));
    if (!html) return object_error_new(errbuf);
    Object* s = object_string_new(html);
    free(html);
    return s;
}

static Object* template_render_string_fn(Object* args) {
    const char* src = mz_arg_string(args, 0);
    if (!src) return mz_errorf("template.render_string(source, data): source must be a string");
    Object* data = mz_argc(args) >= 2 ? args->as.array.elements[1] : NULL;
    char errbuf[1024];
    char* html = mz_template_render_string(src, data, errbuf, sizeof(errbuf));
    if (!html) return object_error_new(errbuf);
    Object* s = object_string_new(html);
    free(html);
    return s;
}

static Object* template_strict_fn(Object* args) {
    int err = 0;
    long long v = mz_arg_int(args, 0, &err);
    if (!err) return mz_errorf("template.strict(bool): expected a boolean");
    mz_template_set_strict((int)v);
    return object_null_new();
}

Object* mz_template_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "render", object_builtin_new_fn("render", template_render_fn));
    env_set(menv, "render_string", object_builtin_new_fn("render_string", template_render_string_fn));
    env_set(menv, "strict", object_builtin_new_fn("strict", template_strict_fn));
    return object_module_new("template", menv);
}
