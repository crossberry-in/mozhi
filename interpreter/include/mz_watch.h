/*
 * mz_watch.h — native file watcher for the Mozhi live development runtime.
 *
 * Watches files and directories and reports coalesced change events.
 * Backends:
 *   - Linux: inotify (non-blocking fd, no polling of file mtimes).
 *   - Other platforms (macOS/…): portable mtime/size scan fallback
 *     (the same code path also serves as the correctness reference).
 *
 * Design rules:
 *   - Events are COALESCED: repeated events for the same path inside the
 *     debounce window produce one event (the latest kind wins).
 *   - Editor save patterns (write temp file + atomic rename) surface as
 *     MODIFIED for the target path.
 *   - Irrelevant build artifacts and editor scratch files are ignored
 *     (see mz_watch_ignore_* below).
 *   - The watcher never blocks indefinitely and never spawns threads;
 *     the live runtime owns the event loop. CPU cost while idle is a
 *     single poll() on the inotify fd (0% when nothing happens).
 *   - Bounded resources: at most MZ_WATCH_MAX_DIRS directories and
 *     MZ_WATCH_MAX_FILES files are watched; overflow is reported via
 *     the truncated flag.
 */
#ifndef MZ_WATCH_H
#define MZ_WATCH_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

typedef enum {
    MZ_WATCH_MODIFIED = 0,  /* content changed (write, atomic rename, chmod) */
    MZ_WATCH_CREATED,       /* new file appeared */
    MZ_WATCH_DELETED,       /* file removed */
    MZ_WATCH_RENAMED        /* file renamed; path carries the OLD path,
                               new path is best-effort in text form below */
} MzWatchKind;

typedef struct {
    MzWatchKind kind;
    char        path[4096];
    char        path2[4096]; /* rename destination, empty otherwise */
} MzWatchEvent;

/* Resource caps (hard, keep the watcher O(small)). */
#define MZ_WATCH_MAX_DIRS 512
#define MZ_WATCH_MAX_FILES 8192

typedef struct MzWatcher MzWatcher;

/* Create/destroy. NULL on allocation failure. */
MzWatcher* mz_watch_create(void);
void       mz_watch_free(MzWatcher* w);

/* Debounce window for coalescing per path (default 250 ms). */
void mz_watch_set_debounce(MzWatcher* w, int ms);

/* Watch one file. Returns 1 when watched, 0 on error (missing file),
 * -1 when the resource cap is reached (truncated). */
int mz_watch_add_file(MzWatcher* w, const char* path);

/* Watch a directory recursively (symlinks are not followed).
 * depth_limit <= 0 means the internal default (8). */
int mz_watch_add_dir(MzWatcher* w, const char* dir, int depth_limit);

/* Drop every watch (does not reset the debounce clock). */
void mz_watch_clear(MzWatcher* w);

/* True when a backend needed to give up part of the tree (cap reached,
 * permission errors). The live runtime surfaces this as a warning and
 * re-scans. */
int mz_watch_truncated(MzWatcher* w);

/* Re-arm after a watch error (backend reset). Returns 1 on success. */
int mz_watch_recover(MzWatcher* w);

/* Drain pending kernel/scan events, coalesce, and write up to max into
 * out[]. Non-blocking: returns immediately. Returns the number of
 * events written (0 when nothing changed). */
int mz_watch_poll(MzWatcher* w, MzWatchEvent* out, int max);

/* Block up to timeout_ms for at least one event, then drain like
 * mz_watch_poll. timeout_ms <= 0 means "return immediately".
 * Returns the number of events written. */
int mz_watch_wait(MzWatcher* w, int timeout_ms, MzWatchEvent* out, int max);

/* Drop every pending event (used after a full re-scan). */
void mz_watch_flush(MzWatcher* w);

/* Ignore rules shared by every backend (also usable by tests). */
int mz_watch_ignored_name(const char* name);   /* file or dir name      */
int mz_watch_ignored_path(const char* path);   /* full path             */
int mz_watch_source_file(const char* path);    /* .mz/.mzx/.toml/.html  */

#ifdef __cplusplus
}
#endif
#endif /* MZ_WATCH_H */
