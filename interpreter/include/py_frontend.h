/*
 * py_frontend.h — Python-subset language frontend (conversion to Mozhi).
 *
 * Part of the Mozhi universal-import system (docs/UNIVERSAL_IMPORT.md).
 * This frontend is a REAL parser — tokenizer + recursive descent with an
 * indentation model — not a regex translation. It converts a supported
 * subset of Python source into Mozhi source text (the textual IR that the
 * `mz` pipeline consumes). The imported source is parsed only; it is never
 * executed by a Python interpreter, no subprocess is spawned, and nothing
 * is downloaded.
 *
 * Scope (frontend version 0.1, see docs/UNIVERSAL_IMPORT.md for the exact
 * supported subset and the documented semantic divergences):
 *   - def functions with positional/default parameters, return
 *   - if/elif/else, while, for-in (iterables and range(...)),
 *     break/continue/pass
 *   - numbers, strings, booleans, None, lists, dicts, indexing,
 *     assignment and augmented assignment
 *   - arithmetic / comparison / boolean operators
 *   - a small, documented builtin mapping (print -> echo, len -> .len(), ...)
 * Everything outside the subset fails the conversion with an explicit,
 * positioned diagnostic (PYFR###). Nothing is silently mis-translated.
 *
 * Resource limits are enforced (source size, token count, nesting depth)
 * so hostile input cannot exhaust memory or stack (spec section 16).
 */
#ifndef PY_FRONTEND_H
#define PY_FRONTEND_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Frontend version (independent of Mozhi releases; reported by mz import). */
#define PY_FRONTEND_VERSION "0.1"

/* Hard resource limits (security: spec section 16). */
#define PY_MAX_SOURCE_BYTES (512 * 1024)   /* 512 KiB per source file      */
#define PY_MAX_TOKENS      200000          /* tokenizer token budget       */
#define PY_MAX_DEPTH       100             /* nesting/paren/recursion cap  */
#define PY_MAX_INDENT      128             /* indentation stack cap        */

/* Maximum number of diagnostics kept for rendering; conversion stops at
 * the first diagnostic (fail-fast) in v0.1, so one entry is normal. */
#define PY_MAX_DIAGS 8

typedef struct {
    char code[16];   /* "PYFR001" ... */
    int line, col;   /* 1-based position in the PYTHON source */
    char message[512];
} PyDiag;

typedef struct {
    PyDiag items[PY_MAX_DIAGS];
    int count;        /* diagnostics stored (<= PY_MAX_DIAGS) */
    int total;        /* total diagnostics produced (may exceed cap) */
} PyDiagList;

/* ---------- frontend registry -----------------------------------------
 * Language frontends plug in here. Later frontends (javascript, ...) are
 * added as new mz_frontend_* implementation files; the interpreter and
 * CLI only talk to this registry. */
const char* mz_frontend_version(const char* lang);
/* 1 when a frontend for `lang` is compiled into this binary. */
int mz_frontend_available(const char* lang);
/* Convert `lang` source into Mozhi source text. Returns a malloc'd string
 * on success (caller frees). Returns NULL on failure and fills *diags. */
char* mz_frontend_convert(const char* lang, const char* source, size_t len,
                          PyDiagList* diags);
/* Convenience: python frontend directly. Same contract as above. */
char* py_frontend_convert(const char* source, size_t len, PyDiagList* diags);

#ifdef __cplusplus
}
#endif

#endif /* PY_FRONTEND_H */
