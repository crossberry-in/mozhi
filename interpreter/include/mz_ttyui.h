/*
 * mz_ttyui.h — interactive terminal UI for package operations.
 *
 * Realtime feedback for `mz install` / `mz pkg install` on a TTY:
 * colored icon step lines and a live "[####      ] 42%" download bar.
 *
 * Every entry point is a NO-OP unless the interactive UI is allowed:
 *   - stderr is a TTY (never pollutes redirected output or CI logs),
 *   - NO_COLOR is unset (https://no-color.org),
 *   - TERM is not "dumb",
 *   - MZ_NO_UI is unset,
 *   - JSON output mode is off (mz_ttyui_set_json(1)).
 * Plain-text stdout/stderr behavior of every command is unchanged —
 * scripts, tests and CI see exactly what they saw before.
 */
#ifndef MZ_TTYUI_H
#define MZ_TTYUI_H

#ifdef __cplusplus
extern "C" {
#endif

/* 1 when the interactive UI may draw on stderr. */
int mz_ttyui_enabled(void);

/* Force-disable every UI drawing (JSON output mode). */
void mz_ttyui_set_json(int on);

/* One colored step line with an icon. kind is one of:
 *   "ok"   green check      "err"  red cross
 *   "warn" yellow marker    "info" cyan arrow
 *   "down" blue download    "work" magenta gear
 *   "pkg"  magenta package
 * Respects a subset of printf formatting. */
void mz_ttyui_step(const char* kind, const char* fmt, ...);

/* Dim indented detail line (no icon). */
void mz_ttyui_note(const char* fmt, ...);

/* Inline task with a label ("fetching manifest (user/repo) ...") that
 * mz_ttyui_task_end() resolves to a check/cross on the same line. */
void mz_ttyui_task_begin(const char* fmt, ...);
void mz_ttyui_task_end(int ok);

/* Live download progress. total == 0 means "unknown size": a spinner
 * plus the received byte count is drawn instead of a percentage. */
void mz_ttyui_progress_begin(const char* label);
void mz_ttyui_progress_update(const char* label,
                              unsigned long long cur, unsigned long long total);
void mz_ttyui_progress_end(int ok, const char* label);

#ifdef __cplusplus
}
#endif

#endif /* MZ_TTYUI_H */
