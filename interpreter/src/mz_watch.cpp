/*
 * mz_watch.cpp — native file watcher implementation.
 *
 * Linux backend: one non-blocking inotify fd watches every directory of
 * the tree plus individually added files; poll() wakes the caller and a
 * single read drains the kernel queue. Each watch descriptor is mapped
 * back to its directory path inside the watcher instance. Events are
 * coalesced per path with a debounce window, so editor save storms
 * collapse into one change report. Atomic saves (write .tmp, rename
 * over target) arrive as MOVED_TO/CLOSE_WRITE and are reported as
 * MODIFIED of the target path.
 *
 * Portable fallback (non-Linux, or MZ_WATCH_FORCE_POLL=1 for tests):
 * periodic scan of (mtime, size, inode) per watched file plus the same
 * coalescing. The scan runs only while waiting, so idle CPU stays at
 * zero when no timeout is requested.
 */
#include "mz_watch.h"

#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__) && !defined(MZ_WATCH_FORCE_POLL)
#define MZ_WATCH_HAVE_INOTIFY 1
#include <sys/inotify.h>
#endif

#define MZ_WATCH_MAX_DEBOUNCE_SLOTS 512

struct MzWatcher {
    char  (*files)[4096];
    long*  f_mtime;
    long*  f_size;
    long*  f_ino;
    int    f_count;
    int    f_truncated;

    char (*dirs)[4096];
    int   d_count;
    int   d_truncated;

    /* coalescing table */
    char  (*last_emit_path)[4096];
    long long* last_emit_ms;
    int   last_count;

    /* rename tracking: last MOVED_FROM inside the debounce window */
    char  rename_from[4096];
    long long rename_from_ms;

    /* trailing-edge debounce: changes that arrived while a path's
       window was open are emitted once the window closes, so the
       LAST content always surfaces (rapid-save coalescing) */
    char (*deferred_path)[4096];
    MzWatchKind* deferred_kind;
    long long*   deferred_due;
    int          deferred_count;

    int debounce_ms;

    MzWatchEvent* pending;
    int           pending_count;
    int           pending_cap;

#ifdef MZ_WATCH_HAVE_INOTIFY
    int ifd;
    /* wd -> directory path map (per watcher, no globals) */
    int* wd_ids;
    char (*wd_paths)[4096];
    int  wd_count;
    int  wd_cap;
#endif
};

/* ---------------- helpers ---------------- */

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int stat_file(const char* path, long* mtime, long* size, long* ino) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    /* millisecond precision: same-second edits must still be seen.
       Linux (glibc and musl) exposes nanosecond mtime as st_mtim;
       macOS names the same field st_mtimespec; anything else falls
       back to whole seconds. */
#if defined(__linux__) || defined(__GLIBC__)
    long long ms = (long long)st.st_mtim.tv_sec * 1000 +
                   st.st_mtim.tv_nsec / 1000000;
#elif defined(__APPLE__)
    /* Apple exposes nanosecond mtime under two views: st_mtimespec in
       the Darwin view and st_mtime+st_mtimensec in the strict
       _POSIX_C_SOURCE view (which the Makefile defines). Both give the
       same millisecond precision here. */
#if defined(_POSIX_C_SOURCE) && !defined(_DARWIN_C_SOURCE)
    long long ms = (long long)st.st_mtime * 1000 +
                   st.st_mtimensec / 1000000;
#else
    long long ms = (long long)st.st_mtimespec.tv_sec * 1000 +
                   st.st_mtimespec.tv_nsec / 1000000;
#endif
#elif defined(st_mtim)
    long long ms = (long long)st.st_mtim.tv_sec * 1000 +
                   st.st_mtim.tv_nsec / 1000000;
#else
    long long ms = (long long)st.st_mtime * 1000;
#endif
    if (mtime) *mtime = (long)ms;
    if (size)  *size  = (long)st.st_size;
    if (ino)   *ino   = (long)st.st_ino;
    return 1;
}

static int str_eq(const char* a, const char* b) { return strcmp(a, b) == 0; }

static void join_path(char* out, size_t cap, const char* dir, const char* name) {
    size_t dl = strlen(dir);
    if (dl && dir[dl - 1] == '/') snprintf(out, cap, "%s%s", dir, name);
    else snprintf(out, cap, "%s/%s", dir, name);
}

/* ---------------- ignore rules ---------------- */

int mz_watch_ignored_name(const char* name) {
    static const char* const NAMES[] = {
        ".git", "node_modules", "__pycache__", ".DS_Store", "dist",
        "build", "out", ".cache", ".venv", "target",
        ".mozhi", NULL
    };
    if (!name || !name[0] || str_eq(name, ".") || str_eq(name, "..")) return 1;
    for (int i = 0; NAMES[i]; i++)
        if (str_eq(name, NAMES[i])) return 1;
    size_t n = strlen(name);
    if (n && name[n - 1] == '~') return 1;
    if (name[0] == '#' && n && name[n - 1] == '#') return 1;
    if (n > 4 && str_eq(name + n - 4, ".swp")) return 1;
    if (n > 4 && str_eq(name + n - 4, ".swx")) return 1;
    if (name[0] == '.' && n > 1 && name[1] == '#') return 1;
    return 0;
}

int mz_watch_ignored_path(const char* path) {
    if (!path) return 1;
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (mz_watch_ignored_name(base)) return 1;
    static const char* const EXTS[] = {
        ".o", ".obj", ".a", ".so", ".dylib", ".dll", ".pyc", ".class",
        ".tmp", ".log", ".orig", ".rej", ".gmon", NULL
    };
    for (int i = 0; EXTS[i]; i++) {
        size_t bl = strlen(base), el = strlen(EXTS[i]);
        if (bl > el && str_eq(base + bl - el, EXTS[i])) return 1;
    }
    return 0;
}

int mz_watch_source_file(const char* path) {
    static const char* const EXTS[] = { ".mz", ".mzx", ".toml", ".html", NULL };
    if (!path) return 0;
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (mz_watch_ignored_name(base)) return 0;
    for (int i = 0; EXTS[i]; i++) {
        size_t bl = strlen(base), el = strlen(EXTS[i]);
        if (bl > el && str_eq(base + bl - el, EXTS[i])) return 1;
    }
    return 0;
}

/* ---------------- lifecycle ---------------- */

MzWatcher* mz_watch_create(void) {
    MzWatcher* w = (MzWatcher*)calloc(1, sizeof(MzWatcher));
    if (!w) return NULL;
    w->debounce_ms = 250;
    w->files = (char(*)[4096])calloc(MZ_WATCH_MAX_FILES, sizeof(*w->files));
    w->f_mtime = (long*)calloc(MZ_WATCH_MAX_FILES, sizeof(long));
    w->f_size  = (long*)calloc(MZ_WATCH_MAX_FILES, sizeof(long));
    w->f_ino   = (long*)calloc(MZ_WATCH_MAX_FILES, sizeof(long));
    w->dirs    = (char(*)[4096])calloc(MZ_WATCH_MAX_DIRS, sizeof(*w->dirs));
    w->last_emit_path =
        (char(*)[4096])calloc(MZ_WATCH_MAX_DEBOUNCE_SLOTS, sizeof(*w->last_emit_path));
    w->last_emit_ms =
        (long long*)calloc(MZ_WATCH_MAX_DEBOUNCE_SLOTS, sizeof(long long));
    w->pending_cap = 64;
    w->pending =
        (MzWatchEvent*)calloc((size_t)w->pending_cap, sizeof(MzWatchEvent));
    w->deferred_path =
        (char(*)[4096])calloc(MZ_WATCH_MAX_DEBOUNCE_SLOTS, sizeof(*w->deferred_path));
    w->deferred_kind =
        (MzWatchKind*)calloc(MZ_WATCH_MAX_DEBOUNCE_SLOTS, sizeof(MzWatchKind));
    w->deferred_due =
        (long long*)calloc(MZ_WATCH_MAX_DEBOUNCE_SLOTS, sizeof(long long));
    if (!w->files || !w->f_mtime || !w->f_size || !w->f_ino || !w->dirs ||
        !w->last_emit_path || !w->last_emit_ms || !w->pending ||
        !w->deferred_path || !w->deferred_kind || !w->deferred_due) {
        mz_watch_free(w);
        return NULL;
    }
#ifdef MZ_WATCH_HAVE_INOTIFY
    /* MZ_WATCH_FORCE_POLL=1 selects the portable scan backend at
       runtime (used by tests and by exotic filesystems where inotify
       misreports); the inotify fd stays closed and every branch
       degrades to the scan path */
    w->ifd = getenv("MZ_WATCH_FORCE_POLL") ? -1
                                           : inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (w->ifd < 0) w->ifd = -1;
    w->wd_cap = 64;
    w->wd_ids = (int*)calloc((size_t)w->wd_cap, sizeof(int));
    w->wd_paths =
        (char(*)[4096])calloc((size_t)w->wd_cap, sizeof(*w->wd_paths));
    if (!w->wd_ids || !w->wd_paths) {
        mz_watch_free(w);
        return NULL;
    }
#endif
    return w;
}

void mz_watch_free(MzWatcher* w) {
    if (!w) return;
#ifdef MZ_WATCH_HAVE_INOTIFY
    if (w->ifd >= 0) close(w->ifd);
    free(w->wd_ids);
    free(w->wd_paths);
#endif
    free(w->files); free(w->f_mtime); free(w->f_size); free(w->f_ino);
    free(w->dirs); free(w->last_emit_path); free(w->last_emit_ms);
    free(w->pending);
    free(w->deferred_path); free(w->deferred_kind); free(w->deferred_due);
    free(w);
}

void mz_watch_set_debounce(MzWatcher* w, int ms) {
    if (w && ms >= 0) w->debounce_ms = ms;
}

void mz_watch_clear(MzWatcher* w) {
    if (!w) return;
    w->f_count = 0;
    w->d_count = 0;
    w->f_truncated = 0;
    w->d_truncated = 0;
    w->rename_from[0] = 0;
#ifdef MZ_WATCH_HAVE_INOTIFY
    w->wd_count = 0;
    if (w->ifd >= 0) {
        close(w->ifd);
        w->ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (w->ifd < 0) w->ifd = -1;
    }
#endif
}

int mz_watch_truncated(MzWatcher* w) {
    return w && (w->f_truncated || w->d_truncated);
}

void mz_watch_flush(MzWatcher* w) {
    if (!w) return;
    w->pending_count = 0;
    w->deferred_count = 0;
#ifdef MZ_WATCH_HAVE_INOTIFY
    if (w->ifd >= 0) {
        char buf[65536] __attribute__((aligned(8)));
        for (;;) {
            ssize_t n = read(w->ifd, buf, sizeof(buf));
            if (n <= 0) break; /* EAGAIN (non-blocking) or EOF */
        }
    }
#endif
}

/* ---------------- pending events + coalescing ---------------- */

static int file_index(const MzWatcher* w, const char* path) {
    for (int i = 0; i < w->f_count; i++)
        if (str_eq(w->files[i], path)) return i;
    return -1;
}

static int dir_index(const MzWatcher* w, const char* path) {
    for (int i = 0; i < w->d_count; i++)
        if (str_eq(w->dirs[i], path)) return i;
    return -1;
}

static void pending_push(MzWatcher* w, MzWatchKind kind,
                         const char* path, const char* path2) {
    if (w->pending_count >= w->pending_cap) {
        int nc = w->pending_cap * 2;
        if (nc > 4096) nc = 4096;
        if (nc == w->pending_cap) return; /* hard cap: drop */
        MzWatchEvent* np = (MzWatchEvent*)realloc(
            w->pending, (size_t)nc * sizeof(MzWatchEvent));
        if (!np) return;
        w->pending = np;
        w->pending_cap = nc;
    }
    MzWatchEvent* ev = &w->pending[w->pending_count++];
    memset(ev, 0, sizeof(*ev));
    ev->kind = kind;
    snprintf(ev->path, sizeof(ev->path), "%s", path);
    if (path2) snprintf(ev->path2, sizeof(ev->path2), "%s", path2);
}

/* remember a coalesced change; emitted when its window closes */
static void observe_defer(MzWatcher* w, MzWatchKind kind,
                          const char* path, long long due) {
    for (int i = 0; i < w->deferred_count; i++) {
        if (str_eq(w->deferred_path[i], path)) {
            if (kind != MZ_WATCH_MODIFIED || w->deferred_kind[i] == MZ_WATCH_MODIFIED)
                w->deferred_kind[i] = kind;
            if (due > w->deferred_due[i]) w->deferred_due[i] = due;
            return;
        }
    }
    if (w->deferred_count >= MZ_WATCH_MAX_DEBOUNCE_SLOTS) return;
    int i = w->deferred_count++;
    snprintf(w->deferred_path[i], 4096, "%s", path);
    w->deferred_kind[i] = kind;
    w->deferred_due[i] = due;
}

/* move expired deferred changes into the pending queue */
static void flush_deferred(MzWatcher* w) {
    long long t = now_ms();
    int i = 0;
    while (i < w->deferred_count) {
        if (t >= w->deferred_due[i]) {
            pending_push(w, w->deferred_kind[i], w->deferred_path[i], NULL);
            /* align the emit clock so the next burst starts fresh */
            for (int k = 0; k < w->last_count; k++)
                if (str_eq(w->last_emit_path[k], w->deferred_path[i]))
                    w->last_emit_ms[k] = t;
            w->deferred_path[i][0] = 0;
            w->deferred_kind[i] = w->deferred_kind[w->deferred_count - 1];
            snprintf(w->deferred_path[i], 4096, "%s",
                     w->deferred_path[w->deferred_count - 1]);
            w->deferred_due[i] = w->deferred_due[w->deferred_count - 1];
            w->deferred_count--;
        } else {
            i++;
        }
    }
}

/* record an observable change, honoring the debounce window */
static void observe(MzWatcher* w, MzWatchKind kind,
                    const char* path, const char* path2) {
    if (!path || mz_watch_ignored_path(path)) return;
    /* rename pairing: MOVED_FROM then MOVED_TO within the window */
    if (kind == MZ_WATCH_DELETED && w->rename_from[0] &&
        now_ms() - w->rename_from_ms < (long long)w->debounce_ms * 4) {
        /* wait for the pair: buffer as pending rename */
        pending_push(w, MZ_WATCH_RENAMED, w->rename_from, path);
        w->rename_from[0] = 0;
        return;
    }
    long long t = now_ms();
    for (int i = 0; i < w->last_count; i++) {
        if (str_eq(w->last_emit_path[i], path)) {
            if (t - w->last_emit_ms[i] < (long long)w->debounce_ms) {
                /* trailing edge: remember the change and emit it when
                   the window closes (never lose the final content) */
                w->last_emit_ms[i] = t;
                observe_defer(w, kind, path,
                              t + (long long)w->debounce_ms);
                return;
            }
            w->last_emit_ms[i] = t;
            pending_push(w, kind, path, path2);
            return;
        }
    }
    if (w->last_count < MZ_WATCH_MAX_DEBOUNCE_SLOTS) {
        snprintf(w->last_emit_path[w->last_count], 4096, "%s", path);
        w->last_emit_ms[w->last_count] = t;
        w->last_count++;
    }
    pending_push(w, kind, path, path2);
}

/* ---------------- registration ---------------- */

#ifdef MZ_WATCH_HAVE_INOTIFY
static int wd_map_put(MzWatcher* w, int wd, const char* path) {
    if (w->wd_count == w->wd_cap) {
        int nc = w->wd_cap * 2;
        int* ni = (int*)realloc(w->wd_ids, (size_t)nc * sizeof(int));
        char (*np)[4096] =
            (char(*)[4096])realloc(w->wd_paths, (size_t)nc * sizeof(*np));
        if (!ni || !np) {
            if (ni) w->wd_ids = ni;
            if (np) w->wd_paths = np;
            return -1;
        }
        w->wd_ids = ni;
        w->wd_paths = np;
        w->wd_cap = nc;
    }
    w->wd_ids[w->wd_count] = wd;
    snprintf(w->wd_paths[w->wd_count], 4096, "%s", path);
    w->wd_count++;
    return wd;
}

static const char* wd_map_path(MzWatcher* w, int wd) {
    for (int i = 0; i < w->wd_count; i++)
        if (w->wd_ids[i] == wd) return w->wd_paths[i];
    return NULL;
}

static void wd_map_forget(MzWatcher* w, int wd) {
    for (int i = 0; i < w->wd_count; i++) {
        if (w->wd_ids[i] == wd) {
            w->wd_ids[i] = w->wd_ids[w->wd_count - 1];
            snprintf(w->wd_paths[i], 4096, "%s", w->wd_paths[w->wd_count - 1]);
            w->wd_count--;
            return;
        }
    }
}

static int watch_dir_inotify(MzWatcher* w, const char* dir) {
    if (w->ifd < 0) return -1;
    int wd = inotify_add_watch(w->ifd, dir,
                               IN_CREATE | IN_DELETE | IN_MOVED_FROM |
                               IN_MOVED_TO | IN_MODIFY | IN_ATTRIB |
                               IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF);
    if (wd < 0) return -1;
    return wd_map_put(w, wd, dir);
}
#endif

static void scan_dir(MzWatcher* w, const char* dir, int depth);

static int add_file_int(MzWatcher* w, const char* path) {
    if (mz_watch_ignored_path(path)) return 0;
    if (file_index(w, path) >= 0) return 1;
    if (w->f_count >= MZ_WATCH_MAX_FILES) { w->f_truncated = 1; return -1; }
    long mt, sz, ino;
    if (!stat_file(path, &mt, &sz, &ino)) return 0;
    int idx = w->f_count++;
    snprintf(w->files[idx], 4096, "%s", path);
    w->f_mtime[idx] = mt;
    w->f_size[idx]  = sz;
    w->f_ino[idx]   = ino;
#ifdef MZ_WATCH_HAVE_INOTIFY
    /* register the parent directory once: file events then arrive
       event-driven (IN_MODIFY / IN_CLOSE_WRITE / IN_MOVED_TO) instead
       of waiting for the periodic scan */
    {
        char dir[4096];
        snprintf(dir, sizeof(dir), "%s", path);
        char* slash = strrchr(dir, '/');
        if (slash) {
            *slash = 0;
            if (!dir[0]) snprintf(dir, sizeof(dir), "/");
            if (dir_index(w, dir) < 0 && w->d_count < MZ_WATCH_MAX_DIRS) {
                snprintf(w->dirs[w->d_count++], 4096, "%s", dir);
                watch_dir_inotify(w, dir);
            }
        }
    }
#endif
    return 1;
}

static void scan_dir(MzWatcher* w, const char* dir, int depth) {
    if (depth < 0) return;
    DIR* d = opendir(dir);
    if (!d) { w->d_truncated = 1; return; }
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (mz_watch_ignored_name(e->d_name)) continue;
        char child[4096];
        join_path(child, sizeof(child), dir, e->d_name);
        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (dir_index(w, child) >= 0) continue;
            if (w->d_count < MZ_WATCH_MAX_DIRS) {
                snprintf(w->dirs[w->d_count++], 4096, "%s", child);
#ifdef MZ_WATCH_HAVE_INOTIFY
                watch_dir_inotify(w, child);
#endif
                scan_dir(w, child, depth - 1);
            } else {
                w->d_truncated = 1;
            }
        } else if (S_ISREG(st.st_mode) && mz_watch_source_file(child)) {
            add_file_int(w, child);
        }
    }
    closedir(d);
}

int mz_watch_add_file(MzWatcher* w, const char* path) {
    if (!w || !path) return 0;
    return add_file_int(w, path);
}

int mz_watch_add_dir(MzWatcher* w, const char* dir, int depth_limit) {
    if (!w || !dir) return 0;
    struct stat st;
    if (stat(dir, &st) != 0) return 0;
    if (S_ISREG(st.st_mode)) return add_file_int(w, dir);
    if (!S_ISDIR(st.st_mode)) return 0;
    if (dir_index(w, dir) >= 0) return 1;
    if (w->d_count >= MZ_WATCH_MAX_DIRS) { w->d_truncated = 1; return -1; }
    snprintf(w->dirs[w->d_count++], 4096, "%s", dir);
#ifdef MZ_WATCH_HAVE_INOTIFY
    watch_dir_inotify(w, dir);
#endif
    scan_dir(w, dir, depth_limit > 0 ? depth_limit : 8);
    return 1;
}

int mz_watch_recover(MzWatcher* w) {
    if (!w) return 0;
#ifdef MZ_WATCH_HAVE_INOTIFY
    if (w->ifd < 0) {
        w->ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (w->ifd < 0) return 0;
    }
#endif
    int nfiles = w->f_count, ndirs = w->d_count;
    char (*files)[4096] =
        (char(*)[4096])malloc((size_t)(nfiles > 0 ? nfiles : 1) * 4096);
    char (*dirs)[4096] =
        (char(*)[4096])malloc((size_t)(ndirs > 0 ? ndirs : 1) * 4096);
    if (!files || !dirs) { free(files); free(dirs); return 0; }
    memcpy(files, w->files, (size_t)nfiles * 4096);
    memcpy(dirs, w->dirs, (size_t)ndirs * 4096);
    w->f_count = 0;
    w->d_count = 0;
    for (int i = 0; i < ndirs; i++) mz_watch_add_dir(w, dirs[i], 8);
    for (int i = 0; i < nfiles; i++) mz_watch_add_file(w, files[i]);
    free(files);
    free(dirs);
    mz_watch_flush(w);
    return 1;
}

/* ---------------- inotify drain (Linux) ---------------- */

#ifdef MZ_WATCH_HAVE_INOTIFY

static void drain_inotify(MzWatcher* w) {
    if (w->ifd < 0) return;
    char buf[65536] __attribute__((aligned(8)));
    for (;;) {
        ssize_t n = read(w->ifd, buf, sizeof(buf));
        if (n < 0) break;              /* EAGAIN: queue empty (or EINTR) */
        if (n == 0) break;
        ssize_t off = 0;
        while (off + (ssize_t)sizeof(struct inotify_event) <= n) {
            struct inotify_event* ie =
                (struct inotify_event*)(void*)(buf + off);
            off += (ssize_t)sizeof(struct inotify_event) + ie->len;
            if (ie->mask & IN_Q_OVERFLOW) { w->d_truncated = 1; continue; }
            const char* dirpath = wd_map_path(w, ie->wd);
            if (ie->mask & IN_IGNORED) { wd_map_forget(w, ie->wd); continue; }
            if (!dirpath) continue;
            const char* nm = (ie->len > 0) ? ie->name : "";
            char full[4096];
            if (nm[0]) join_path(full, sizeof(full), dirpath, nm);
            else snprintf(full, sizeof(full), "%s", dirpath);

            if (ie->mask & IN_MOVED_FROM) {
                snprintf(w->rename_from, sizeof(w->rename_from), "%s", full);
                w->rename_from_ms = now_ms();
                continue;
            }
            if (ie->mask & IN_MOVED_TO) {
                if (w->rename_from[0]) {
                    observe(w, MZ_WATCH_RENAMED, w->rename_from, full);
                    w->rename_from[0] = 0;
                    /* the destination content is current */
                    observe(w, MZ_WATCH_MODIFIED, full, NULL);
                } else {
                    /* atomic save: rename onto an existing target */
                    observe(w, MZ_WATCH_MODIFIED, full, NULL);
                }
                if (ie->mask & IN_ISDIR) {
                    /* new dir arrived via rename: watch it */
                    if (dir_index(w, full) < 0 &&
                        w->d_count < MZ_WATCH_MAX_DIRS) {
                        snprintf(w->dirs[w->d_count++], 4096, "%s", full);
                        watch_dir_inotify(w, full);
                    }
                }
                continue;
            }
            if (ie->mask & (IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE))
                observe(w, MZ_WATCH_MODIFIED, full, NULL);
            if (ie->mask & IN_CREATE) {
                observe(w, MZ_WATCH_CREATED, full, NULL);
                if ((ie->mask & IN_ISDIR) && dir_index(w, full) < 0 &&
                    w->d_count < MZ_WATCH_MAX_DIRS) {
                    snprintf(w->dirs[w->d_count++], 4096, "%s", full);
                    watch_dir_inotify(w, full);
                }
            }
            if (ie->mask & IN_DELETE)
                observe(w, MZ_WATCH_DELETED, full, NULL);
            if (ie->mask & (IN_DELETE_SELF | IN_MOVE_SELF)) {
                wd_map_forget(w, ie->wd);
                observe(w, MZ_WATCH_DELETED, dirpath, NULL);
            }
        }
    }
}

#endif /* MZ_WATCH_HAVE_INOTIFY */

/* ---------------- poll / wait ---------------- */

int mz_watch_poll(MzWatcher* w, MzWatchEvent* out, int max) {
    if (!w || !out || max <= 0) return 0;
    flush_deferred(w);
#ifdef MZ_WATCH_HAVE_INOTIFY
    drain_inotify(w);
#endif
    int n = w->pending_count < max ? w->pending_count : max;
    memcpy(out, w->pending, (size_t)n * sizeof(MzWatchEvent));
    if (n < w->pending_count)
        memmove(w->pending, w->pending + n,
                (size_t)(w->pending_count - n) * sizeof(MzWatchEvent));
    w->pending_count -= n;
    return n;
}

/* compare the watched-file table against the filesystem and report
 * diffs (fallback backend on non-Linux; safety net on Linux) */
static void scan_files(MzWatcher* w) {
    for (int i = 0; i < w->f_count; i++) {
        long mt, sz, ino;
        if (!stat_file(w->files[i], &mt, &sz, &ino)) {
            if (!(w->f_mtime[i] == 0 && w->f_size[i] == 0 && w->f_ino[i] == -1)) {
                observe(w, MZ_WATCH_DELETED, w->files[i], NULL);
                w->f_mtime[i] = 0; w->f_size[i] = 0; w->f_ino[i] = -1;
            }
            continue;
        }
        if (mt != w->f_mtime[i] || sz != w->f_size[i] || ino != w->f_ino[i]) {
            observe(w, MZ_WATCH_MODIFIED, w->files[i], NULL);
            w->f_mtime[i] = mt; w->f_size[i] = sz; w->f_ino[i] = ino;
        }
    }
}

int mz_watch_wait(MzWatcher* w, int timeout_ms, MzWatchEvent* out, int max) {
    if (!w) return 0;
    MzWatchEvent immediate[8];
    int got = mz_watch_poll(w, immediate, 8);
    if (got > 0) {
        int put = got < max ? got : max;
        memcpy(out, immediate, (size_t)put * sizeof(MzWatchEvent));
        /* if the caller's buffer was smaller, keep the rest pending */
        int rest = got - put;
        if (rest > 0) {
            /* re-push the unconsumed tail in front of the queue */
            if (w->pending_count + rest <= w->pending_cap) {
                memmove(w->pending + rest, w->pending,
                        (size_t)w->pending_count * sizeof(MzWatchEvent));
                memcpy(w->pending, immediate + put,
                       (size_t)rest * sizeof(MzWatchEvent));
                w->pending_count += rest;
            }
        }
        return put;
    }
#if defined(MZ_WATCH_HAVE_INOTIFY)
    if (w->ifd >= 0 && timeout_ms > 0) {
        struct pollfd pfd;
        pfd.fd = w->ifd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, timeout_ms);
        (void)pr;
        drain_inotify(w);
        scan_files(w);
    } else if (timeout_ms > 0) {
        /* portable scan backend (forced or inotify unavailable) */
        struct timespec ts;
        ts.tv_sec = timeout_ms / 1000;
        ts.tv_nsec = (long)(timeout_ms % 1000) * 1000000L;
        nanosleep(&ts, NULL);
        scan_files(w);
    }
#else
    if (timeout_ms > 0) {
        struct timespec ts;
        ts.tv_sec = timeout_ms / 1000;
        ts.tv_nsec = (long)(timeout_ms % 1000) * 1000000L;
        nanosleep(&ts, NULL);
        scan_files(w);
    }
#endif
    return mz_watch_poll(w, out, max);
}
