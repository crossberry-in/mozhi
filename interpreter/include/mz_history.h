/*
 * mz_history.h — Error history for the Mozhi Error Intelligence Engine.
 *
 * A small, configurable JSONL store of past diagnostics so `mz errors`,
 * `mz errors --history/--last/--json/--clear` and the similar-error
 * analyzer have real data to work with.
 *
 * Storage rules:
 *   - path: $MOZHI_ERROR_LOG when set (any writable path, or the value
 *     "off"/"none"/"0" to disable), else $XDG_CACHE_HOME/mozhi/
 *     errors.jsonl, else ~/.cache/mozhi/errors.jsonl
 *   - MOZHI_NO_ERROR_HISTORY=1 disables the store completely
 *   - the store is pruned to the newest MZ_HISTORY_MAX records on
 *     every append, so it never grows unbounded
 *   - nothing is written for successful runs (no errors, no warnings)
 */
#ifndef MZ_HISTORY_H
#define MZ_HISTORY_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include "mz_diag.h"

#define MZ_HISTORY_MAX 500

typedef struct {
    char id[16];        /* "#000124"                                */
    char ts[32];        /* UTC timestamp "2026-12-08T10:11:12Z"     */
    char cmd[24];       /* "run" | "check" | "lint" | ...           */
    char code[16];      /* specific code, e.g. "PARSE001"           */
    char unified[16];   /* unified code, e.g. "SRC001"              */
    char severity[12];  /* "error" | "warning" | ...                */
    char file[512];
    int  line, column;
    char message[160];  /* diagnostic title                         */
    char reason[768];
    char help[768];
    int  exit_code;
} MzHistoryRecord;

/* Resolve the active store path ("" when disabled). */
const char* mz_history_path(char* buf, size_t buflen);
int mz_history_enabled(void);

/* Append every active (unsuppressed) diagnostic of a finalized engine.
 * Returns the number of records written (0 when disabled/nothing to
 * write). Never fatal: failures to write are silent no-ops. */
int mz_history_append(const MZDiagnostics* d, const char* cmd, int exit_code);

/* Load all records, oldest first. Returns the count; *out receives a
 * malloc'd array the caller frees with mz_history_record_free(). */
int mz_history_load_all(MzHistoryRecord** out);
void mz_history_record_free(MzHistoryRecord* records);

/* Delete the store. Returns 0 on success (also when it never existed). */
int mz_history_clear(void);

/* Number of records currently stored (0 when disabled). */
int mz_history_count(void);

/* ---------- record -> JSON / text helpers (shared with CLI) ---------- */

/* Escape a string for embedding into JSON (malloc'd; mirrors
 * mz_diag_json_escape). */
char* mz_history_json_escape(const char* s);

#ifdef __cplusplus
}
#endif

#endif /* MZ_HISTORY_H */
