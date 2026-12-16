/*
 * mz_diff.h — line-based diff engine for the Mozhi live development
 * runtime (green = added, red = removed, yellow = modified block
 * header, gray/dim = unchanged context).
 *
 * Algorithm: Myers O(ND) greedy diff over line hashes with prefix and
 * suffix trimming (clean for live-edit scale; no external dependency).
 * Very large inputs (> MZ_DIFF_MAX_LINES) fall back to a single
 * replace-block report instead of consuming unbounded memory.
 *
 * Correctness notes:
 *   - Lines are byte sequences without the trailing newline; UTF-8 is
 *     handled naturally because splitting happens only at '\n'.
 *   - A trailing newline does not create an extra empty line, matching
 *     git's view of source files.
 */
#ifndef MZ_DIFF_H
#define MZ_DIFF_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>

typedef enum {
    MZ_DIFF_EQUAL = 0,
    MZ_DIFF_ADD,   /* line exists only in the new text  */
    MZ_DIFF_DEL    /* line exists only in the old text  */
} MzDiffOp;

typedef struct {
    MzDiffOp op;
    int  line_old;   /* 1-based line in old text, 0 when op == ADD */
    int  line_new;   /* 1-based line in new text, 0 when op == DEL */
    char* text;      /* malloc'd line content (no newline)         */
    int   modified;  /* 1 when inside a detected remove+add pair   */
} MzDiffEntry;

typedef struct {
    MzDiffEntry* items;
    int          count;
    int          added;     /* ADD lines                  */
    int          removed;   /* DEL lines                  */
    int          modified_blocks;
    int          truncated; /* input too large: coarse block */
} MzDiff;

#define MZ_DIFF_MAX_LINES 20000

/* Diff two texts (either may be NULL/empty). Returns 0 on success,
 * -1 on allocation failure. The caller frees with mz_diff_free. */
int mz_diff_compute(const char* old_text, const char* new_text, MzDiff* out);

void mz_diff_free(MzDiff* d);

/* Colored rendering. color: -1=auto-from-stream(not implemented here,
 * pass 0/1), 0=off, 1=ANSI. context: unchanged context lines to show
 * around change blocks (0 = only changes). max_output caps emitted
 * lines (-1 = unlimited). Writes to `out`. */
void mz_diff_render(FILE* out, const MzDiff* d, int color,
                    int context, int max_output);

/* Diff two files on disk. Either path may be NULL or "-" (empty text).
 * Returns mz_diff_compute's status; missing files behave as empty. */
int mz_diff_files(const char* old_path, const char* new_path, MzDiff* out);

/* Read a whole file into a malloc'd NUL-terminated buffer.
 * Returns NULL when unreadable; *out_len optional. */
char* mz_diff_read_file(const char* path, long* out_len);

#ifdef __cplusplus
}
#endif
#endif /* MZ_DIFF_H */
