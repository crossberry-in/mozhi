/*
 * mz_fix.h — Safe auto-fix framework for the Mozhi Error Intelligence
 * Engine.
 *
 * Rules:
 *   - fixes are deterministic rewrites derived from registered
 *     diagnostics (currently LEX001 '^'->'**' and LEX003 unknown
 *     escape sequences)
 *   - scanning never modifies anything
 *   - `mz fix <file>` shows a preview diff only
 *   - writing requires the explicit `--apply` flag; nothing is ever
 *     modified automatically
 */
#ifndef MZ_FIX_H
#define MZ_FIX_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include <stddef.h>

#define MZ_FIX_MAX 64

typedef struct {
    int  line;               /* 1-based                                  */
    int  column;             /* 1-based code point column                */
    char old_text[64];       /* exact text being replaced                */
    char new_text[64];       /* replacement text                         */
    char code[16];           /* diagnostic code the fix belongs to       */
    char description[256];
} MzFixCandidate;

/* Scan a source for safe, deterministic fixes. Returns the number of
 * candidates written to `out` (up to max). */
int mz_fix_scan(const char* source, MzFixCandidate* out, int max);

/* Apply candidates by rewriting the file in place. Writes a .bak copy
 * next to the target first (best effort, removed on success). Returns
 * the number of rewrites applied, or -1 on I/O failure. */
int mz_fix_apply(const char* path, const char* source,
                 const MzFixCandidate* fixes, int n);

#ifdef __cplusplus
}
#endif

#endif /* MZ_FIX_H */
