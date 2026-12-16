/*
 * mz_diag.cpp — Central diagnostics engine (see include/mz_diag.h).
 *
 * Single source of truth for error codes: the MZ_CODE_REGISTRY table
 * below. The documentation site (mozhi-doc) is generated from this
 * table by scripts/gen_error_docs.py, and tests/check scripts assert
 * that every registered code has a live documentation page.
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#endif
#include "mz_diag.h"

#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/ioctl.h>

/* ================================================================
 * Code registry — the one and only place where codes are defined.
 * Severity / category / title are stable public API: never rename a
 * code, never change an existing title's meaning (docs link to it).
 * ================================================================ */
static const MZCodeInfo MZ_CODE_REGISTRY[] = {
    /* --- unified code families (Error Intelligence Engine, 3.14.0) ----
     * One stable code per error family. Extensible: new codes are
     * appended, existing codes are never renamed or renumbered.       */
    { "SRC001",     MZ_SEV_ERROR,   MZ_CAT_PARSER,  "syntax error"                           },
    { "SRC002",     MZ_SEV_ERROR,   MZ_CAT_LEXER,   "unknown token"                          },
    { "TYP001",     MZ_SEV_ERROR,   MZ_CAT_TYPE,    "type mismatch"                          },
    { "IMP001",     MZ_SEV_ERROR,   MZ_CAT_IMPORT,  "import error"                           },
    { "BLD001",     MZ_SEV_ERROR,   MZ_CAT_COMPILER,"build error"                            },
    { "RT001",      MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "runtime error"                          },
    { "RT002",      MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "execution fuel exhausted"               },
    { "MEM001",     MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "memory error"                           },
    { "ABI001",     MZ_SEV_ERROR,   MZ_CAT_COMPILER,"ABI compatibility error"                },
    { "IO001",      MZ_SEV_ERROR,   MZ_CAT_CLI,     "file I/O error"                         },
    { "USG001",     MZ_SEV_ERROR,   MZ_CAT_CLI,     "command usage error"                    },
    /* --- lexer ------------------------------------------------------- */
    { "LEX001",     MZ_SEV_ERROR,   MZ_CAT_LEXER,   "illegal character in source"            },
    { "LEX002",     MZ_SEV_ERROR,   MZ_CAT_LEXER,   "unterminated string literal"            },
    { "LEX003",     MZ_SEV_WARNING, MZ_CAT_LEXER,   "unknown escape sequence in string"      },
    { "LEX004",     MZ_SEV_ERROR,   MZ_CAT_LEXER,   "unterminated block comment"             },
    /* --- parser ------------------------------------------------------ */
    { "PARSE001",   MZ_SEV_ERROR,   MZ_CAT_PARSER,  "unexpected token"                       },
    { "PARSE002",   MZ_SEV_ERROR,   MZ_CAT_PARSER,  "unbalanced delimiter"                   },
    { "PARSE003",   MZ_SEV_ERROR,   MZ_CAT_PARSER,  "invalid assignment target"              },
    { "PARSE004",   MZ_SEV_ERROR,   MZ_CAT_PARSER,  "expected an expression"                 },
    { "PARSE005",   MZ_SEV_ERROR,   MZ_CAT_PARSER,  "unexpected end of input"                },
    /* --- name resolution --------------------------------------------- */
    { "NAME001",    MZ_SEV_ERROR,   MZ_CAT_NAME,    "undefined variable"                     },
    { "NAME002",    MZ_SEV_ERROR,   MZ_CAT_NAME,    "undefined function"                     },
    /* --- runtime ------------------------------------------------------ */
    { "RUNTIME001", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "type mismatch"                          },
    { "RUNTIME002", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "division by zero"                       },
    { "RUNTIME003", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "index out of range"                     },
    { "RUNTIME004", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "undefined method"                       },
    { "RUNTIME006", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "stack overflow"                         },
    { "RUNTIME007", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "value is not callable"                  },
    { "RUNTIME009", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "runtime error"                          },
    { "RUNTIME010", MZ_SEV_ERROR,   MZ_CAT_RUNTIME, "wrong number of arguments"              },
    /* --- imports ------------------------------------------------------ */
    { "IMPORT001",  MZ_SEV_ERROR,   MZ_CAT_IMPORT,  "module not found"                       },
    { "IMPORT002",  MZ_SEV_ERROR,   MZ_CAT_IMPORT,  "invalid import syntax"                  },
    { "IMPORT003",  MZ_SEV_ERROR,   MZ_CAT_IMPORT,  "imported module contains errors"        },
    { "IMPORT004",  MZ_SEV_ERROR,   MZ_CAT_IMPORT,  "unsafe import path"                     },
    /* --- language frontends (universal import) ------------------------ */
    { "MZFR001",    MZ_SEV_ERROR,   MZ_CAT_IMPORT,  "language frontend not implemented"      },
    { "PYFR003",    MZ_SEV_ERROR,   MZ_CAT_PARSER,  "python frontend conversion error"       },
    /* --- standard library --------------------------------------------- */
    { "STDLIB001",  MZ_SEV_ERROR,   MZ_CAT_STDLIB,  "invalid argument to built-in function"  },
    /* --- CLI ----------------------------------------------------------- */
    { "CLI001",     MZ_SEV_ERROR,   MZ_CAT_CLI,     "cannot open file"                       },
    { "CLI002",     MZ_SEV_ERROR,   MZ_CAT_CLI,     "unknown command"                        },
    { "CLI003",     MZ_SEV_ERROR,   MZ_CAT_CLI,     "missing required argument"              },
    { "CLI004",     MZ_SEV_INFO,    MZ_CAT_CLI,     "diagnostic output truncated"            },
    /* --- live development ---------------------------------------------- */
    { "MZDV001",    MZ_SEV_ERROR,   MZ_CAT_CLI,     "MZX runner unavailable"                 },
    /* --- package manager ----------------------------------------------- */
    { "PKG001",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "installation failed"                    },
    { "PKG002",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "invalid manifest"                       },
    { "PKG003",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "package not found"                      },
    { "PKG004",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "dependency resolution failed"           },
    { "PKG005",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "version not found"                      },
    { "PKG006",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "circular dependency"                    },
    { "PKG007",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "git unavailable"                        },
    { "PKG008",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "package already installed"              },
    { "PKG009",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "package import failed"                  },
    { "PKG010",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "exported symbol not found"              },
    { "PKG011",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "private symbol access"                  },
    { "PKG012",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "mzx verification failed"                },
    { "PKG013",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "runtime abi mismatch"                   },
    { "PKG014",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "invalid library package"                },
    { "PKG015",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "dependency conflict"                    },
    { "PKG016",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "package integrity failure"              },
    /* --- registry manager (`mz i rg`, 3.16.4) ------------------------- */
    { "RG1001",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "registry usage error"                   },
    { "RG1002",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "registry already configured"            },
    { "RG1003",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "unknown registry"                       },
    { "RG2001",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "registry unreachable"                   },
    { "RG2002",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "registry manifest is not valid JSON"    },
    { "RG2003",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "invalid registry manifest"              },
    { "RG2004",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "registry manifest not found"            },
    { "RG3001",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "registry is private or token rejected"  },
    { "RG4001",     MZ_SEV_ERROR,   MZ_CAT_PKG,     "unsafe registry removal"                },
};

#define MZ_CODE_REGISTRY_N ((int)(sizeof(MZ_CODE_REGISTRY) / sizeof(MZ_CODE_REGISTRY[0])))

const MZCodeInfo* mz_diag_lookup(const char* code) {
    if (!code) return NULL;
    for (int i = 0; i < MZ_CODE_REGISTRY_N; i++) {
        if (strcmp(MZ_CODE_REGISTRY[i].code, code) == 0) return &MZ_CODE_REGISTRY[i];
    }
    return NULL;
}

int mz_diag_registry_count(void) { return MZ_CODE_REGISTRY_N; }
const MZCodeInfo* mz_diag_registry_at(int i) {
    if (i < 0 || i >= MZ_CODE_REGISTRY_N) return NULL;
    return &MZ_CODE_REGISTRY[i];
}

const char* mz_diag_docs_base(void) {
    /* Verified live URL (GitHub Pages project site, clean-URL routing).
     * Never change this to an unverified domain. */
    return "https://crossberry-in.github.io/mozhi-doc/errors";
}

const char* mz_diag_json_schema(void) { return "mozhi.diagnostics.v1"; }

const char* mz_diag_docs_url(const char* code, char* buf, size_t buflen) {
    if (mz_diag_lookup(code)) {
        snprintf(buf, buflen, "%s/%s", mz_diag_docs_base(), code);
    } else {
        /* Fallback: the always-present error index — never a dead link. */
        snprintf(buf, buflen, "%s", mz_diag_docs_base());
    }
    return buf;
}

/* ================================================================
 * Names
 * ================================================================ */
const char* mz_severity_name(MZSeverity sev) {
    switch (sev) {
        case MZ_SEV_ERROR:   return "error";
        case MZ_SEV_WARNING: return "warning";
        case MZ_SEV_INFO:    return "info";
        case MZ_SEV_HINT:    return "hint";
        case MZ_SEV_DEBUG:   return "debug";
        case MZ_SEV_TRACE:   return "trace";
    }
    return "error";
}

const char* mz_severity_label(MZSeverity sev) { return mz_severity_name(sev); }

const char* mz_category_name(MZDiagCategory c) {
    switch (c) {
        case MZ_CAT_LEXER:   return "lexer";
        case MZ_CAT_PARSER:  return "parser";
        case MZ_CAT_TYPE:    return "type";
        case MZ_CAT_NAME:    return "name";
        case MZ_CAT_RUNTIME: return "runtime";
        case MZ_CAT_IMPORT:  return "import";
        case MZ_CAT_COMPILER:return "compiler";
        case MZ_CAT_STDLIB:  return "standard-library";
        case MZ_CAT_CLI:     return "cli";
    }
    return "parser";
}

/* ================================================================
 * Engine core
 * ================================================================ */
void mz_diag_init(MZDiagnostics* d) {
    memset(d, 0, sizeof(*d));
    d->color = -1; /* unresolved */
}

void mz_diag_free(MZDiagnostics* d) {
    free(d->items);
    d->items = NULL;
    d->count = d->cap = 0;
    d->finalized = 0;
}

void mz_diag_set_source(MZDiagnostics* d, const char* source, const char* filename) {
    d->source = source;
    d->file = filename ? filename : "<input>";
}

static int env_flag_set(const char* name) {
    const char* v = getenv(name);
    return v && v[0] && strcmp(v, "0") != 0;
}

void mz_diag_set_output_mode(MZDiagnostics* d, int json_mode, int force_color, int verbose) {
    d->json_mode = json_mode ? 1 : 0;
    d->verbose = verbose ? 1 : 0;
    if (force_color == 0 || force_color == 1) {
        d->color = force_color;
    } else if (getenv("NO_COLOR") || env_flag_set("MOZHI_NO_COLOR") ||
               (getenv("TERM") && strcmp(getenv("TERM"), "dumb") == 0)) {
        d->color = 0;
    } else {
        d->color = isatty(fileno(stderr)) ? 1 : 0;
    }
    /* terminal width */
    d->width = 100;
    const char* wenv = getenv("MOZHI_DIAG_WIDTH");
    if (wenv && atoi(wenv) > 20) d->width = atoi(wenv) > 500 ? 500 : atoi(wenv);
    if (!d->json_mode) {
        struct winsize ws;
        if (ioctl(2, TIOCGWINSZ, &ws) == 0 && ws.ws_col >= 40) {
            int w = ws.ws_col > 140 ? 140 : (int)ws.ws_col;
            if (w < d->width) d->width = w;
        }
    }
}

static void diag_grow(MZDiagnostics* d) {
    if (d->count < d->cap) return;
    d->cap = d->cap ? d->cap * 2 : 16;
    d->items = static_cast<MZDiagnostic*>(realloc(d->items, sizeof(MZDiagnostic) * (size_t)d->cap));
}

static void diag_vreason(MZDiagnostic* dst, const char* fmt, va_list ap) {
    vsnprintf(dst->reason, sizeof(dst->reason), fmt ? fmt : "", ap);
}

static int diag_dup_exists(const MZDiagnostics* d, const MZDiagnostic* cand) {
    for (int i = 0; i < d->count; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->severity == cand->severity && it->line == cand->line &&
            it->column == cand->column && it->end_line == cand->end_line &&
            it->end_column == cand->end_column &&
            strcmp(it->code, cand->code) == 0 &&
            strcmp(it->title, cand->title) == 0 &&
            strcmp(it->reason, cand->reason) == 0) return 1;
    }
    return 0;
}

static MZDiagnostic* diag_add(MZDiagnostics* d, const char* code,
                              MZSeverity sev, MZDiagCategory cat,
                              int line, int column, int end_line, int end_column) {
    diag_grow(d);
    MZDiagnostic* it = &d->items[d->count++];
    memset(it, 0, sizeof(*it));
    snprintf(it->code, sizeof(it->code), "%s", code);
    it->severity = sev;
    it->category = cat;
    it->line = line; it->column = column;
    it->end_line = end_line; it->end_column = end_column;
    if (d->file) snprintf(it->file, sizeof(it->file), "%s", d->file);
    const MZCodeInfo* info = mz_diag_lookup(code);
    snprintf(it->title, sizeof(it->title), "%s", info ? info->title : "diagnostic");
    return it;
}

void mz_diag_emit(MZDiagnostics* d, const char* code,
                  MZSeverity sev, MZDiagCategory cat,
                  int line, int column, int end_line, int end_column,
                  const char* reason_fmt, ...) {
    if (d->finalized) return;
    if (d->count >= MZ_DIAG_MAX) return; /* hard cap, noted by finalize */
    MZDiagnostic cand;
    memset(&cand, 0, sizeof(cand));
    snprintf(cand.code, sizeof(cand.code), "%s", code);
    cand.severity = sev; cand.category = cat;
    cand.line = line; cand.column = column;
    cand.end_line = end_line; cand.end_column = end_column;
    if (d->file) snprintf(cand.file, sizeof(cand.file), "%s", d->file);
    const MZCodeInfo* info = mz_diag_lookup(code);
    snprintf(cand.title, sizeof(cand.title), "%s", info ? info->title : "diagnostic");
    va_list ap;
    va_start(ap, reason_fmt);
    diag_vreason(&cand, reason_fmt, ap);
    va_end(ap);
    if (diag_dup_exists(d, &cand)) return;
    MZDiagnostic* it = diag_add(d, code, sev, cat, line, column, end_line, end_column);
    snprintf(it->reason, sizeof(it->reason), "%s", cand.reason);
}

void mz_diag_emit_code(MZDiagnostics* d, const char* code,
                       int line, int column, int end_line, int end_column,
                       const char* reason_fmt, ...) {
    const MZCodeInfo* info = mz_diag_lookup(code);
    MZSeverity sev = info ? info->severity : MZ_SEV_ERROR;
    MZDiagCategory cat = info ? info->category : MZ_CAT_PARSER;
    va_list ap;
    va_start(ap, reason_fmt);
    char reason[768];
    vsnprintf(reason, sizeof(reason), reason_fmt ? reason_fmt : "", ap);
    va_end(ap);
    mz_diag_emit(d, code, sev, cat, line, column, end_line, end_column, "%s", reason);
}

void mz_diag_set_help(MZDiagnostics* d, const char* help_fmt, ...) {
    if (d->count == 0) return;
    MZDiagnostic* it = &d->items[d->count - 1];
    va_list ap;
    va_start(ap, help_fmt);
    vsnprintf(it->help, sizeof(it->help), help_fmt, ap);
    va_end(ap);
}

void mz_diag_set_related(MZDiagnostics* d, const char* code) {
    if (d->count == 0 || !code) return;
    MZDiagnostic* it = &d->items[d->count - 1];
    if (it->related_count < 8) {
        snprintf(it->related[it->related_count], 16, "%s", code);
        it->related_count++;
    }
}

/* Cascade suppression + truncation note. */
void mz_diag_finalize(MZDiagnostics* d) {
    if (d->finalized) return;
    d->finalized = 1;

    /* 1) group cascades: same code repeated on the same line — keep the
     *    first occurrence, suppress the rest (they are reactions to the
     *    same root cause). Independent errors on other lines survive. */
    for (int i = 1; i < d->count; i++) {
        MZDiagnostic* it = &d->items[i];
        if (it->suppressed) continue;
        for (int j = 0; j < i; j++) {
            MZDiagnostic* pri = &d->items[j];
            if (pri->suppressed || pri->line != it->line) continue;
            int same_root = strcmp(pri->code, it->code) == 0;
            int cascade_after_illegal =
                it->line == pri->line && pri->column <= it->column &&
                strncmp(pri->code, "LEX", 3) == 0 &&
                (strncmp(it->code, "PARSE", 5) == 0);
            if (same_root || cascade_after_illegal) {
                it->suppressed = 1;
                if (pri->related_count < 8)
                    snprintf(pri->related[pri->related_count++], 16, "%s", it->code);
                break;
            }
        }
    }

    /* 1b) root-cause promotion: when a lexer problem (illegal character,
     *     unterminated string/comment) exists on a line, the parser
     *     errors on that same line are consequences of reading the bad
     *     token stream — group them under the lexer diagnostic. */
    for (int i = 0; i < d->count; i++) {
        MZDiagnostic* lex = &d->items[i];
        if (lex->suppressed || strncmp(lex->code, "LEX", 3) != 0) continue;
        for (int j = 0; j < d->count; j++) {
            MZDiagnostic* par = &d->items[j];
            if (j == i || par->suppressed) continue;
            if (par->line != lex->line || strncmp(par->code, "PARSE", 5) != 0) continue;
            if (lex->line == 0) continue;
            par->suppressed = 1;
            if (lex->related_count < 8)
                snprintf(lex->related[lex->related_count++], 16, "%s", par->code);
        }
    }

    /* 2) if anything was dropped by the hard cap, say so */
    int dropped = 0; /* emit() silently ignores overflow; approximate */
    if (d->count >= MZ_DIAG_MAX) dropped = 1;
    if (dropped) {
        MZDiagnostic* it = diag_add(d, "CLI004", MZ_SEV_INFO, MZ_CAT_CLI, 0, 0, 0, 0);
        snprintf(it->reason, sizeof(it->reason),
                 "diagnostics reached the internal limit of %d entries; "
                 "fix the reported errors and re-run to see the rest",
                 MZ_DIAG_MAX);
    }
}

int mz_diag_error_count(const MZDiagnostics* d) {
    int n = 0;
    for (int i = 0; i < d->count; i++)
        if (!d->items[i].suppressed && d->items[i].severity == MZ_SEV_ERROR) n++;
    return n;
}

int mz_diag_active_count(const MZDiagnostics* d) {
    int n = 0;
    for (int i = 0; i < d->count; i++) if (!d->items[i].suppressed) n++;
    return n;
}

int mz_diag_exit_code(const MZDiagnostics* d) {
    return mz_diag_error_count(d) > 0 ? 1 : 0;
}

/* Small Levenshtein distance used for "did you mean" suggestions. */
int mz_edit_distance(const char* a, const char* b) {
    int la = (int)strlen(a), lb = (int)strlen(b);
    if (la == 0) return lb;
    if (lb == 0) return la;
    static int row[256];
    if (lb >= 256) return 99;
    for (int j = 0; j <= lb; j++) row[j] = j;
    for (int i = 1; i <= la; i++) {
        int prev = row[0];
        row[0] = i;
        for (int j = 1; j <= lb; j++) {
            int cur = row[j];
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int m = prev + cost;
            if (row[j - 1] + 1 < m) m = row[j - 1] + 1;
            if (row[j] + 1 < m) m = row[j] + 1;
            row[j] = m;
            prev = cur;
        }
    }
    return row[lb];
}

/* Map a plain error message (from OBJ_ERROR values raised deep inside
 * builtins/native modules where no AST node is available) to the best
 * matching registered code, and record it as a diagnostic without a
 * source span. Skipped when the message is already covered. */
void mz_diag_classify_message(MZDiagnostics* d, const char* msg) {
    if (!d || !msg || !msg[0]) return;
    /* already recorded with this exact text? */
    for (int i = 0; i < d->count; i++) {
        if (strcmp(d->items[i].reason, msg) == 0) return;
    }
    static const struct { const char* prefix; const char* code; } PREFIXES[] = {
        { "http:",       "STDLIB001" },
        { "json:",       "STDLIB001" },
        { "db:",         "STDLIB001" },
        { "fs:",         "STDLIB001" },
        { "math:",       "STDLIB001" },
        { "template:",   "STDLIB001" },
        { "web:",        "STDLIB001" },
        { "Division by zero",        "RUNTIME002" },
        { "Undefined variable",      "NAME001"    },
        { "Index out of bounds",     "RUNTIME003" },
        { "String index out of bounds", "RUNTIME003" },
        { "Stack overflow",          "RUNTIME006" },
        { "Execution fuel exhausted", "RT002"     },
        { "Cannot import",           "IMPORT001"  },
        { "Unknown builtin function","NAME002"    },
        { "Invalid assignment target", "PARSE003" },
        { "assignment target",       "PARSE003" },
    };
    char code[16] = "RUNTIME009";
    for (size_t i = 0; i < sizeof(PREFIXES) / sizeof(PREFIXES[0]); i++) {
        if (strncmp(msg, PREFIXES[i].prefix, strlen(PREFIXES[i].prefix)) == 0) {
            snprintf(code, sizeof(code), "%s", PREFIXES[i].code);
            break;
        }
    }
    if (strstr(msg, "not callable")) snprintf(code, sizeof(code), "RUNTIME007");
    else if (strstr(msg, "is not a function")) snprintf(code, sizeof(code), "RUNTIME007");
    else if (strstr(msg, "not a function")) snprintf(code, sizeof(code), "RUNTIME007");
    else if (strstr(msg, "expects") && strstr(msg, "argument")) snprintf(code, sizeof(code), "RUNTIME010");
    else if (strstr(msg, "has no member")) snprintf(code, sizeof(code), "NAME001");
    else if (strstr(msg, "index")) snprintf(code, sizeof(code), "RUNTIME003");
    mz_diag_emit_code(d, code, 0, 0, 0, 0, "%s", msg);
}
