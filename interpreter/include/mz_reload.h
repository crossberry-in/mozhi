/*
 * mz_reload.h — hot reload engine: run generations and safe child
 * process management for the Mozhi live development runtime
 * (spec sections 4 and 11).
 *
 * Each restart is a new GENERATION. The engine guarantees:
 *   - no overlapping executions (starting a run cancels the previous
 *     one first, waiting for its pipes to drain),
 *   - safe child teardown: SIGTERM to the child's PROCESS GROUP, a
 *     grace window, then SIGKILL to whatever remains; every child is
 *     reaped (no orphans, no zombies),
 *   - stable-file validation and unchanged-content detection are
 *     provided as helpers used by the orchestrator,
 *   - an injectable clock for deterministic tests (spawns, grace
 *     windows and durations all use it).
 */
#ifndef MZ_RELOAD_H
#define MZ_RELOAD_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>

typedef enum {
    MZ_RUN_IDLE = 0,
    MZ_RUN_STARTING,
    MZ_RUN_RUNNING,
    MZ_RUN_EXITED,   /* finished by itself; exit_code valid */
    MZ_RUN_FAILED,   /* nonzero exit */
    MZ_RUN_CRASHED,  /* terminated by a signal; term_sig valid */
    MZ_RUN_CANCELED  /* stopped by the engine (SIGTERM/SIGKILL) */
} MzRunState;

typedef struct MzRunManager MzRunManager;

typedef struct {
    long long generation;   /* starts at 1, increments per run   */
    long long pid;          /* child pid (-1 when none)          */
    MzRunState state;
    int exit_code;          /* waitpid status exit (state EXITED/FAILED) */
    int term_sig;           /* fatal signal (state CRASHED)      */
    long long started_ms;   /* manager-relative                  */
    long long ended_ms;     /* 0 while running                   */
    int stdout_fd;
    int stderr_fd;
} MzRunInfo;

/* Callback invoked when a run reaches a terminal state (exited,
 * failed, crashed, canceled). Called from the reaper thread context;
 * keep it quick — it must not call back into the manager. */
typedef void (*MzRunDoneFn)(void* user, const MzRunInfo* info);

MzRunManager* mz_reload_create(void);
void mz_reload_free(MzRunManager* rm);

/* Injectable monotonic clock (ms). NULL = CLOCK_MONOTONIC. */
void mz_reload_set_clock(MzRunManager* rm, long long (*clock_ms)(void));

/* spawn: argv[0..n] is the child command line (no shell). Returns 0
 * and fills *info (generation, pid, pipe fds) on success. The previous
 * run, if any, is stopped first. */
int mz_reload_spawn(MzRunManager* rm, char* const argv[], int argc,
                    MzRunInfo* info);

/* Stop the active run: TERM to the process group, wait grace_ms, then
 * KILL survivors. Reaps the child. Returns 0 when no run was active. */
int mz_reload_stop(MzRunManager* rm, int grace_ms);

/* Non-blocking poll of the active run. Returns 1 when the run reached
 * a terminal state since the last poll (info updated), else 0. */
int mz_reload_poll(MzRunManager* rm, MzRunInfo* info);

/* Block until the active run finishes (or NULL info: just wait). */
int mz_reload_wait(MzRunManager* rm, MzRunInfo* info);

/* Current generation (0 before the first spawn). */
long long mz_reload_generation(MzRunManager* rm);

/* Last known run info copy. */
void mz_reload_last_info(const MzRunManager* rm, MzRunInfo* out);

/* Register the completion callback (may be set once). */
void mz_reload_on_done(MzRunManager* rm, MzRunDoneFn fn, void* user);

/* ---- helpers shared with the orchestrator ---- */

/* True when the file's size+mtime are unchanged across `stable_ms`
 * (editor save validation). Returns 0 on missing file. */
int mz_reload_file_stable(const char* path, int stable_ms);

/* 64-bit FNV-1a of file content; returns 0 on read failure. */
unsigned long long mz_reload_content_hash(const char* path);

/* Resolve the running executable's absolute path: /proc/self/exe on
 * Linux, argv0 fallback elsewhere. Writes into buf. */
int mz_reload_self_exe(char* buf, size_t cap, const char* argv0);

#ifdef __cplusplus
}
#endif
#endif /* MZ_RELOAD_H */
