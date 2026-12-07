/*
 * mz_errors.h — Universal Error Intelligence Engine (Mozhi).
 *
 * One knowledge layer ON TOP of the central diagnostics engine
 * (mz_diag.h) shared by lexer, parser, semantic checks, interpreter,
 * compiler/native backend, MZX runtime, module/import system and the
 * build system.  It does not replace mz_diag: every diagnostic still
 * keeps its stable specific code (LEX001, PARSE002, ...); this engine
 * adds:
 *
 *   - the unified error-code registry (SRC/TYP/IMP/BLD/RT/MEM/ABI/IO
 *     families, extensible without breaking compatibility)
 *   - a legacy-code -> unified-code mapping
 *   - a per-code knowledge base (root cause / suggestion / fix)
 *   - unique Error IDs ("#000124")
 *   - the smart error formatter (colored / plain, width-aware)
 *   - the local analyzer (root cause, similar errors, grouping,
 *     dependency view, context-aware suggestions)
 *
 * Compatibility: existing output formats and codes are unchanged.
 * New capabilities are additive (see docs/ERROR_ENGINE.md).
 */
#ifndef MZ_ERRORS_H
#define MZ_ERRORS_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include <stddef.h>
#include "mz_diag.h"

/* ---------- unified code registry ---------- */

typedef struct {
    const char* code;         /* unified code, e.g. "RT002"            */
    const char* title;        /* stable headline                       */
    const char* cause;        /* typical root cause                    */
    const char* suggestion;   /* what to do about it                   */
    const char* fix;          /* concrete command (NULL when none)     */
    const char* family;       /* "source" | "type" | "runtime" | ...   */
} MzErrorInfo;

/* Look up a unified code OR any legacy code (returns the info of the
 * unified family the legacy code maps to). NULL when unknown. */
const MzErrorInfo* mz_errors_lookup(const char* code);

/* Map a legacy/specific code ("LEX001") to its unified code ("SRC002").
 * Unified codes map to themselves. NULL when the code is unknown. */
const char* mz_errors_unified(const char* code);

/* All unified codes (registry iteration, for `mz errors --codes`). */
int mz_errors_registry_count(void);
const MzErrorInfo* mz_errors_at(int index);

/* Every specific (legacy) code that maps to the given unified code.
 * out receives up to cap pointers; returns how many were written. */
int mz_errors_family_members(const char* unified_code,
                             const char** out, int cap);

/* ---------- Error IDs ---------- */

/* Assign sequential Error IDs to the active diagnostics of a finalized
 * engine. The base is the number of records in the error history, so
 * IDs are stable across runs on one machine ("#000124"). Idempotent:
 * diagnostics that already carry an ID keep it. */
void mz_errors_assign_ids(MZDiagnostics* d);

/* ---------- smart formatter ---------- */

/* Render one diagnostic in the smart layout:
 *
 *   [ERROR] RT002: Execution fuel exhausted
 *
 *   File: benchmark.mz
 *   Line: 24
 *   Column: 8
 *
 *     24 | while (true) { work() }
 *        |        ^
 *
 *   Cause:
 *   Execution exceeded the configured fuel limit.
 *
 *   Suggestion:
 *   Increase the fuel limit.
 *
 *   Fix:
 *   mz run benchmark.mz --fuel 1000000000
 *
 *   Docs:   https://.../errors/RT002
 *   Error ID: #000124
 *
 * Works colored and non-colored (color = resolved ANSI switch), honors
 * the terminal width and shows a highlighted source snippet when the
 * engine carries the source and the diagnostic has a position. */
void mz_errors_render_smart(FILE* out, const MZDiagnostics* d,
                            const MZDiagnostic* it, int color);

/* Render every active diagnostic smart-formatted, with a summary
 * header when `header` is non-zero. */
void mz_errors_render_all(FILE* out, const MZDiagnostics* d,
                          int header, int color);

/* ---------- local analyzer ---------- */

typedef struct {
    int  primary_index;        /* root-cause index into d->items (-1 none) */
    char primary_code[16];     /* its specific code, e.g. "PARSE002"      */
    char primary_unified[16];  /* its unified code, e.g. "SRC001"         */
    int  active;               /* unsuppressed diagnostics                 */
    int  suppressed;           /* grouped/cascade diagnostics              */
    int  groups;               /* distinct unified codes among active      */
    char groups_csv[128];      /* the distinct unified codes               */
    char chain[256];           /* dependency view: "LEX001 -> PARSE001"    */
    char similar_summary[256]; /* similar past error, "" when none         */
    char suggestion[768];      /* context-aware advice ("" when none)      */
    char try_cmd[256];         /* concrete next command ("" when none)     */
} MzAnalysis;

/* Analyze a finalized engine: root-cause selection, grouping,
 * dependency chain, similar-error detection against the error history
 * (no history access when the store is disabled) and a context-aware
 * suggestion for the root cause. */
void mz_errors_analyze(const MZDiagnostics* d, MzAnalysis* out);

/* Render the analysis block ("Analysis:" section) to `out`. */
void mz_errors_render_analysis(FILE* out, const MzAnalysis* a, int color);

#ifdef __cplusplus
}
#endif

#endif /* MZ_ERRORS_H */
