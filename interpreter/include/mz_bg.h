/*
 * mz_bg.h — Pixel-art error UI background (Mozhi).
 *
 * A tiny shared pixel-art layer for the Universal Error Intelligence
 * Engine UI.  The same logical pixel map (the "MZ" crest over a
 * gradient/wave panel, Sweetie-16 inspired palette) is rendered:
 *
 *   - in C++ by the interpreter CLI  (`mz bg`, `mz doctor` banner,
 *     opt-in crest for `mz errors` / `mz explain` via MOZHI_BG=1)
 *   - in Go by the TUI               (cmd/mozhi-tui/internal/bg)
 *
 * Rendering is cell-based: one logical pixel becomes two terminal
 * cells (ANSI 24-bit background color when color is enabled, plain
 * ASCII density characters otherwise).  No external dependency is
 * added, and the module never changes existing output unless a hook
 * explicitly calls it.
 *
 * Environment:
 *   MOZHI_BG=0   force the crest off everywhere
 *   MOZHI_BG=1   opt-in crest for errors/explain views (doctor and
 *                `mz bg` render by default)
 */
#ifndef MZ_BG_H
#define MZ_BG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>

/* 1 when MOZHI_BG is set to "0"; such callers must not render. */
int mz_bg_env_off(void);

/* 1 when MOZHI_BG is set to "1" (opt-in crest for error views). */
int mz_bg_env_on(void);

/* Logical pixel dimensions of the crest. */
int mz_bg_pixel_width(void);
int mz_bg_pixel_height(void);

/* Logical pixel row `y` as a string of palette characters
 * ('.' = transparent). Rows are constant; no ownership transfer. */
const char* mz_bg_row(int y);

/* Non-zero when the pixel at (x, y) is visible (not transparent). */
int mz_bg_solid_at(int y, int x);

/* Render the crest to `out`.
 *   color != 0 -> ANSI truecolor background cells (2 cells per pixel)
 *   color == 0 -> plain ASCII art, no escape sequences at all
 * Each row ends with '\n'; the crest is `height` rows. */
void mz_bg_render(FILE* out, int color);

/* Machine-readable descriptor:
 * {"type":"mz-bg","schema":"mozhi.pixel-art.v1","width":W,"height":H,
 *  "palette":{"b":"#1a1c2c",...},"mode":"..."}  */
void mz_bg_render_json(FILE* out);

#ifdef __cplusplus
}
#endif
#endif /* MZ_BG_H */
