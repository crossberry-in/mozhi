/*
 * mz_diag.h — Central diagnostics engine for the Mozhi interpreter.
 *
 * One shared model for every subsystem that reports problems:
 * lexer, parser, name resolution, runtime, import loader,
 * standard library and the CLI itself.
 *
 * A diagnostic carries:
 *   - a stable machine-readable code  (e.g. "PARSE002")
 *   - a severity                      (error / warning / info / hint)
 *   - a category                      (lexer / parser / name / runtime / ...)
 *   - a short title + a detailed reason
 *   - a file span (line/column, 1-based, inclusive end)
 *   - an optional suggested fix ("help")
 *   - the official documentation URL generated from the code registry
 *
 * Rendering:
 *   - human text with caret spans, ANSI colors (auto/forced/off)
 *   - machine-readable JSON (schema "mozhi.diagnostics.v1")
 *
 * Compatibility: existing plain error messages are unchanged; this
 * engine ADDS structure. See docs/CLI.md for the JSON schema and
 * coordinate conventions (1-based lines and columns, columns count
 * Unicode code points, a tab counts as one column).
 */
#ifndef MZ_DIAG_H
#define MZ_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include <stddef.h>

/* ---------- severities and categories ---------- */

typedef enum {
    MZ_SEV_ERROR = 0,
    MZ_SEV_WARNING,
    MZ_SEV_INFO,
    MZ_SEV_HINT,
    /* appended in 3.14.0 by the Error Intelligence Engine; existing
     * numeric values are unchanged (append-only ABI). */
    MZ_SEV_DEBUG,
    MZ_SEV_TRACE
} MZSeverity;

typedef enum {
    MZ_CAT_LEXER = 0,
    MZ_CAT_PARSER,
    MZ_CAT_TYPE,
    MZ_CAT_NAME,
    MZ_CAT_RUNTIME,
    MZ_CAT_IMPORT,
    MZ_CAT_COMPILER,
    MZ_CAT_STDLIB,
    MZ_CAT_CLI,
    MZ_CAT_PKG
} MZDiagCategory;

const char* mz_severity_name(MZSeverity sev);   /* "error" | "warning" | ... */
const char* mz_severity_label(MZSeverity sev);  /* "error" (bold colored in TUI) */
const char* mz_category_name(MZDiagCategory c); /* "lexer" | "parser" | ... */

/* ---------- one diagnostic ---------- */

typedef struct {
    char            code[16];       /* stable code, e.g. "PARSE002"          */
    MZSeverity      severity;
    MZDiagCategory  category;
    char            title[160];     /* one-line human summary                */
    char            reason[768];    /* detailed root cause (may be empty)    */
    char            help[768];      /* suggested fix (may be empty)          */
    char            file[512];      /* display path (borrowed copy)          */
    int             line, column;   /* 1-based; 0 = "no position"            */
    int             end_line, end_column; /* inclusive end; 0 = unknown      */
    int             suppressed;     /* cascade-suppressed from primary view  */
    char            related[8][16]; /* codes grouped with this one           */
    int             related_count;
    char            error_id[16];   /* "#000124", set by finalize/assign    */
} MZDiagnostic;

/* ---------- engine ---------- */

#define MZ_DIAG_MAX 200

typedef struct {
    MZDiagnostic* items;
    int           count;
    int           cap;
    const char*   source;           /* borrowed: full program source   */
    const char*   file;             /* borrowed: display file name     */
    int           color;            /* resolved ANSI switch            */
    int           json_mode;        /* render as JSON                  */
    int           verbose;          /* show suppressed cascades        */
    int           width;            /* terminal width cap (>0)         */
    int           finalized;
} MZDiagnostics;

void mz_diag_init(MZDiagnostics* d);
void mz_diag_free(MZDiagnostics* d);

/* Attach the program source + display name (both borrowed; must outlive d). */
void mz_diag_set_source(MZDiagnostics* d, const char* source, const char* filename);

/* Resolve output switches. force_color: -1=auto (isatty), 0=off, 1=on. */
void mz_diag_set_output_mode(MZDiagnostics* d, int json_mode, int force_color, int verbose);

/* Emit a diagnostic with a span. Formatting follows printf. */
void mz_diag_emit(MZDiagnostics* d, const char* code,
                  MZSeverity sev, MZDiagCategory cat,
                  int line, int column, int end_line, int end_column,
                  const char* reason_fmt, ...);

/* Attach a suggested fix to the most recently emitted diagnostic. */
void mz_diag_set_help(MZDiagnostics* d, const char* help_fmt, ...);

/* Attach related codes to the most recently emitted diagnostic. */
void mz_diag_set_related(MZDiagnostics* d, const char* code);

/* Convenience: severity/category/title/help resolved from the code registry.
 * Falls back to a generic entry when the code is unknown. */
void mz_diag_emit_code(MZDiagnostics* d, const char* code,
                       int line, int column, int end_line, int end_column,
                       const char* reason_fmt, ...);

/* Dedup + cascade grouping + cap. Idempotent. */
void mz_diag_finalize(MZDiagnostics* d);

/* Map a plain error message (e.g. from builtins without AST position)
 * to the best matching registered code and record it. No-op when the
 * message is already covered by an existing diagnostic. */
void mz_diag_classify_message(MZDiagnostics* d, const char* msg);

int  mz_diag_error_count(const MZDiagnostics* d); /* unsuppressed ERRORs */
int  mz_diag_active_count(const MZDiagnostics* d);/* unsuppressed total  */
int  mz_diag_exit_code(const MZDiagnostics* d);   /* 1 if any ERROR      */

/* Render to a stream according to json_mode/color. */
void mz_diag_render(const MZDiagnostics* d, FILE* out);

/* ---------- code registry (single source of truth) ---------- */

typedef struct {
    const char*     code;
    MZSeverity      severity;
    MZDiagCategory  category;
    const char*     title;   /* stable short headline */
} MZCodeInfo;

/* NULL when the code is not registered. */
const MZCodeInfo* mz_diag_lookup(const char* code);
int               mz_diag_registry_count(void);
const MZCodeInfo* mz_diag_registry_at(int index);

/* Official documentation URL for a code (falls back to the errors index
 * for unregistered codes). Always a verified, live URL — never a
 * placeholder domain. */
const char* mz_diag_docs_base(void);                       /* ".../errors"    */
const char* mz_diag_docs_url(const char* code, char* buf, size_t buflen);

/* The JSON schema identifier used by --json output. */
const char* mz_diag_json_schema(void);                     /* mozhi.diagnostics.v1 */

/* Escape a string for embedding into JSON (returns malloc'd buffer). */
char* mz_diag_json_escape(const char* s);

/* Levenshtein distance used for "did you mean" suggestions. */
int mz_edit_distance(const char* a, const char* b);

#ifdef __cplusplus
}
#endif

#endif /* MZ_DIAG_H */
