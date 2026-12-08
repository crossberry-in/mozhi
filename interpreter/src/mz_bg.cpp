/*
 * mz_bg.cpp — Pixel-art error UI background (see include/mz_bg.h).
 *
 * The crest is stored as a character map; every character selects a
 * palette entry.  Color mode emits one ANSI 24-bit background escape
 * per run of same-colored pixels (two spaces per logical pixel), so
 * a 42x12 crest renders as 12 terminal rows of 84 cells.  Plain mode
 * maps the palette to ASCII density characters and never emits an
 * escape sequence, keeping output safe for logs, CI and redirects.
 *
 * The map intentionally mirrors cmd/mozhi-tui/internal/bg/bg.go so
 * the interpreter CLI and the Go TUI draw the identical crest.
 */
#include "mz_bg.h"

#include <stdlib.h>
#include <string.h>

/* ---------- pixel map (42 x 12) ----------
 * '.' transparent   'b' deep night   'c' cyan border
 * 'r' red  'o' orange  'y' yellow  'g' green  'u' blue
 * 'm' purple           'w' white (MZ letters)
 *
 * Layout: 2 transparent margins, cyan frame, 36-cell interior.
 * Interior rows: 2 bg + 11 M pixels + 7 bg + 11 Z pixels + 5 bg.
 * Every row is exactly 42 characters (validated by the test suite).
 */
static const char* BG_ROWS[12] = {
    "..cccccccccccccccccccccccccccccccccccccc..",
    "..crrrrrrooooooyyyyyyggggggccccccuuuuuuc..",
    "..cbbww.......wwbbbbbbbwwwwwwwwwwwbbbbbc..",
    "..cbbwww.....wwwbbbbbbb.......www.bbbbbc..",
    "..cbbwwww...wwwwbbbbbbb......www..bbbbbc..",
    "..cbbww.wwwww.wwbbbbbbb.....www...bbbbbc..",
    "..cbbww..www..wwbbbbbbb....www....bbbbbc..",
    "..cbbww...w...wwbbbbbbb...www.....bbbbbc..",
    "..cbbww.......wwbbbbbbb..www......bbbbbc..",
    "..cbbww.......wwbbbbbbbwwwwwwwwwwwbbbbbc..",
    "..cgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcc..",
    "..cccccccccccccccccccccccccccccccccccccc..",
};

#define BG_W 42
#define BG_H 12

/* Sweetie-16 inspired palette (mirrors scripts/make_error_ui_pixelart.py). */
typedef struct {
    char ch;
    int r, g, b;
    char plain;      /* ASCII density char for no-color mode   */
    const char* hex; /* for the JSON descriptor                */
} BgColor;

static const BgColor BG_PALETTE[] = {
    { 'b', 26,  28,  44,  '.', "#1a1c2c" },
    { 'c', 44,  232, 245, '#', "#2ce8f5" },
    { 'r', 228, 59,  68,  '#', "#e43b44" },
    { 'o', 247, 118, 34,  '#', "#f77622" },
    { 'y', 244, 191, 117, '#', "#f4bf75" },
    { 'g', 99,  199, 77,  '#', "#63c74d" },
    { 'u', 91,  110, 225, '#', "#5b6ee1" },
    { 'w', 244, 244, 244, '@', "#f4f4f4" },
    { 'm', 196, 112, 230, '#', "#c470e6" },
};
#define BG_PALETTE_N ((int)(sizeof(BG_PALETTE) / sizeof(BG_PALETTE[0])))

static const BgColor* bg_color_of(char ch) {
    for (int i = 0; i < BG_PALETTE_N; i++)
        if (BG_PALETTE[i].ch == ch) return &BG_PALETTE[i];
    return NULL; /* '.' transparent and anything unknown */
}

/* ---------- public API ---------- */

int mz_bg_env_off(void) {
    const char* v = getenv("MOZHI_BG");
    return (v && strcmp(v, "0") == 0) ? 1 : 0;
}

int mz_bg_env_on(void) {
    const char* v = getenv("MOZHI_BG");
    return (v && strcmp(v, "1") == 0) ? 1 : 0;
}

int mz_bg_pixel_width(void)  { return BG_W; }
int mz_bg_pixel_height(void) { return BG_H; }

const char* mz_bg_row(int y) {
    if (y < 0 || y >= BG_H) return "";
    return BG_ROWS[y];
}

int mz_bg_solid_at(int y, int x) {
    if (y < 0 || y >= BG_H || x < 0 || x >= BG_W) return 0;
    return bg_color_of(BG_ROWS[y][x]) != NULL;
}

void mz_bg_render(FILE* out, int color) {
    if (!out) return;
    for (int y = 0; y < BG_H; y++) {
        const char* row = BG_ROWS[y];
        int x = 0;
        while (x < BG_W) {
            char ch = row[x];
            const BgColor* col = bg_color_of(ch);
            if (!col) {
                if (color) fputs("\x1b[0m ", out);
                else fputc(' ', out);
                x++;
                continue;
            }
            if (!color) {
                fputc(col->plain, out);
                x++;
                continue;
            }
            /* color mode: one escape per run of identical pixels */
            int run = 1;
            while (x + run < BG_W && row[x + run] == ch) run++;
            fprintf(out, "\x1b[48;2;%d;%d;%dm", col->r, col->g, col->b);
            for (int k = 0; k < run; k++) fputs("  ", out);
            x += run;
        }
        fputs(color ? "\x1b[0m\n" : "\n", out);
    }
}

void mz_bg_render_json(FILE* out) {
    if (!out) return;
    fprintf(out, "{\n");
    fprintf(out, "  \"type\": \"mz-bg\",\n");
    fprintf(out, "  \"schema\": \"mozhi.pixel-art.v1\",\n");
    fprintf(out, "  \"width\": %d,\n", BG_W);
    fprintf(out, "  \"height\": %d,\n", BG_H);
    fprintf(out, "  \"palette\": {\n");
    for (int i = 0; i < BG_PALETTE_N; i++) {
        fprintf(out, "    \"%c\": \"%s\"%s\n",
                BG_PALETTE[i].ch, BG_PALETTE[i].hex,
                i + 1 < BG_PALETTE_N ? "," : "");
    }
    fprintf(out, "  },\n");
    fprintf(out, "  \"partOf\": \"Mozhi Universal Error Intelligence Engine UI\"\n");
    fprintf(out, "}\n");
}
