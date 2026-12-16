/*
 * mz_live.h — Mozhi Live Development runtime (orchestrator).
 *
 * Implements:
 *   mz dev <file.mz|.mzx> [--watch] [--verbose] [--no-ui] [--protocol]
 *                          [--debounce-ms N] [--] [script args...]
 *   mz run <file.mz|.mzx> --watch [...same flags...]
 *   mz diff [file] [--live] [--stat] [--git] [--base FILE]
 *                          [--color|--no-color]
 *
 * The program runs as a CHILD PROCESS (the same interpreter binary,
 * re-exec'd), so its process group can be torn down safely on every
 * restart and on Ctrl+C. Output streams live (never buffered until
 * exit), diagnostics are captured from the child's own diagnostics
 * engine, restarts carry generation IDs, and previous-run diagnostics
 * are preserved until the next run replaces them.
 *
 * Editor integration: --protocol switches stdout to JSON-lines events
 * (schema "mozhi.live.v1", documented in docs/LIVE_DEV.md) and reads
 * JSON commands from stdin; the child then runs with --json so exact
 * diagnostic objects can be forwarded.
 */
#ifndef MZ_LIVE_H
#define MZ_LIVE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

typedef struct {
    int watch;          /* restart on change (default on for mz dev) */
    int no_ui;          /* plain streaming: no status scaffolding    */
    int verbose;        /* watcher events + extra detail             */
    int protocol;       /* JSON-lines editor protocol                */
    int debounce_ms;    /* coalescing window      (default 250)      */
    int stable_ms;      /* file stability window  (default 150)      */
    int diff_live;      /* print the diff that triggered a restart   */
    const char* diff_base; /* explicit diff base file (may be NULL)  */
    int color;          /* -1 auto (panel mode colors on stderr), 0/1 */
    int clear_on_restart; /* "clear output" action also from CLI flag */
    int panel_tail;     /* diagnostics panel entry cap (default 10)  */
} MzLiveOptions;

/* Fill defaults. */
void mz_live_options_init(MzLiveOptions* opt);

/* Live run of a .mz or .mzx file. Returns the final exit code
 * convention for a CLI (0 = clean stop, 1 = errors, 130 = Ctrl+C). */
int mz_live_run_file(const char* path, const MzLiveOptions* opt,
                     const char* argv0, int argc, char** argv);

/* `mz diff` command implementation. argv[0..argc) are the arguments
 * after the word "diff". Returns a process exit code. */
int mz_live_diff_cmd(int argc, char** argv, int color_flag);

/* Last-run snapshot storage (shared with the diff command). */
void mz_live_snapshot_store(const char* abs_path, const char* content);
char* mz_live_snapshot_load(const char* abs_path); /* malloc'd or NULL */
void mz_live_snapshot_path(const char* abs_path, char* out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* MZ_LIVE_H */
