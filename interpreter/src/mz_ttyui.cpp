/*
 * mz_ttyui.cpp — interactive terminal UI for package operations.
 *
 * Design rules (see mz_ttyui.h):
 *  - No-ops on every non-TTY / restricted environment; behavior of
 *    scripted runs is byte-identical to the pre-UI CLI.
 *  - ASCII fallback icons when the locale is not UTF-8.
 *  - Line edits use \r + ESC[2K only — no terminal mode changes.
 *  - Progress redraws are throttled (~10 fps) so slow pipes stay smooth.
 */
#include "mz_ttyui.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <string>

using std::string;

namespace {

int  g_json = 0;
int  g_cache = -1;              /* -1 = not computed yet */
bool g_utf8 = true;

const char* const C_RESET  = "\033[0m";
const char* const C_BOLD   = "\033[1m";
const char* const C_DIM    = "\033[2m";
const char* const C_GREEN  = "\033[32m";
const char* const C_RED    = "\033[31m";
const char* const C_YELLOW = "\033[33m";
const char* const C_BLUE   = "\033[34m";
const char* const C_MAGENTA= "\033[35m";
const char* const C_CYAN   = "\033[36m";

/* icon per kind: [0]=utf8 [1]=ascii fallback */
struct Icon { const char* u8; const char* ascii; const char* color; };
const Icon ICONS[] = {
    { "✓",  "[ok]",  C_GREEN },      /* ok   */
    { "✗",  "[X]",   C_RED },        /* err  */
    { "!",  "!",     C_YELLOW },     /* warn */
    { "➜",  "->",    C_CYAN },       /* info */
    { "⬇",  "v",     C_BLUE },       /* down */
    { "⚙",  "*",     C_MAGENTA },    /* work */
    { "▣",  "#",     C_MAGENTA },    /* pkg  */
};

/* spinner frames (braille dots, with |/- fallback) */
const char* SPIN_UTF8[]  = {"⠋","⠙","⠹","⠸","⠼","⠴","⠦","⠧","⠇","⠏"};
const char* SPIN_ASCII[] = {"|","/","-","\\"};

const Icon* icon_for(const char* kind) {
    static const struct { const char* k; int idx; } MAP[] = {
        {"ok",0},{"err",1},{"warn",2},{"info",3},{"down",4},{"work",5},{"pkg",6},
    };
    for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++)
        if (strcmp(kind, MAP[i].k) == 0) return &ICONS[MAP[i].idx];
    return &ICONS[3]; /* info */
}

bool env_truthy(const char* name) {
    const char* v = getenv(name);
    return v && v[0] && strcmp(v, "0") != 0;
}

void compute_cache() {
    if (!isatty(2)) { g_cache = 0; return; }
    if (g_json) { g_cache = 0; return; }
    if (getenv("NO_COLOR") && getenv("NO_COLOR")[0]) { g_cache = 0; return; }
    const char* term = getenv("TERM");
    if (term && strcmp(term, "dumb") == 0) { g_cache = 0; return; }
    if (env_truthy("MZ_NO_UI")) { g_cache = 0; return; }
    g_cache = 1;
    /* UTF-8 icon support: check the locale env chain */
    g_utf8 = false;
    const char* vars[] = {"LC_ALL", "LC_CTYPE", "LANG"};
    for (size_t i = 0; i < 3; i++) {
        const char* v = getenv(vars[i]);
        if (!v || !v[0]) continue;
        /* C/POSIX/latin locales fall back to ASCII icons */
        if (strstr(v, "UTF-8") || strstr(v, "utf8") || strstr(v, "UTF8") ||
            strstr(v, "utf-8")) {
            g_utf8 = true;
            break;
        }
        if (strstr(v, "C.") == v || strcmp(v, "C") == 0 ||
            strcmp(v, "POSIX") == 0) continue;
        /* anything else (e.g. en_US, en_US.ISO-8859-1) is ambiguous:
         * modern terminals are UTF-8, but ASCII never renders wrong */
    }
    if (!g_utf8) {
        /* default to UTF-8 icons on Linux/macOS terminals unless the
         * locale explicitly says C/POSIX (the common install target) */
        g_utf8 = true;
        for (size_t i = 0; i < 3; i++) {
            const char* v = getenv(vars[i]);
            if (v && (strcmp(v, "C") == 0 || strcmp(v, "POSIX") == 0)) {
                g_utf8 = false;
                break;
            }
        }
    }
}

bool allowed() {
    if (g_cache < 0) compute_cache();
    return g_cache == 1;
}

const char* icon_glyph(const Icon* ic) {
    return g_utf8 ? ic->u8 : ic->ascii;
}

/* truncate a UTF-8 string to at most max_chars glyphs (counting
 * continuation bytes as part of one glyph) */
string clip_label(const char* s, size_t max_chars) {
    string in(s ? s : "");
    size_t glyphs = 0, bytes = 0;
    while (bytes < in.size()) {
        unsigned char c = (unsigned char)in[bytes];
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (glyphs == max_chars) return in.substr(0, bytes) + "…";
        bytes += len;
        if (bytes > in.size()) break;
        glyphs++;
    }
    return in;
}

void human_bytes(unsigned long long b, char* out, size_t outlen) {
    if (b >= 1024ull * 1024 * 1024)
        snprintf(out, outlen, "%.1f GB", (double)b / (1024.0 * 1024 * 1024));
    else if (b >= 1024ull * 1024)
        snprintf(out, outlen, "%.1f MB", (double)b / (1024.0 * 1024));
    else if (b >= 1024ull)
        snprintf(out, outlen, "%.1f KB", (double)b / 1024.0);
    else
        snprintf(out, outlen, "%llu B", b);
}

/* monotonic clock in milliseconds (for throttling) */
long long now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

long long g_last_frame_ms = 0;
unsigned g_spin_idx = 0;
string g_task_label;    /* remembered for mz_ttyui_task_end */

void clear_line() { fputs("\r\033[2K", stderr); }

} /* namespace */

extern "C" {

void mz_ttyui_set_json(int on) {
    g_json = on ? 1 : 0;
    g_cache = -1;
}

int mz_ttyui_enabled(void) {
    return allowed() ? 1 : 0;
}

void mz_ttyui_step(const char* kind, const char* fmt, ...) {
    if (!allowed()) return;
    const Icon* ic = icon_for(kind);
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    clear_line();
    fprintf(stderr, "  %s%s%s %s\n", ic->color, icon_glyph(ic), C_RESET, msg);
    fflush(stderr);
}

void mz_ttyui_note(const char* fmt, ...) {
    if (!allowed()) return;
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    fprintf(stderr, "      %s%s%s\n", C_DIM, msg, C_RESET);
    fflush(stderr);
}

void mz_ttyui_task_begin(const char* fmt, ...) {
    if (!allowed()) return;
    char msg[480];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    g_task_label = msg;
    const Icon* ic = icon_for("work");
    fprintf(stderr, "  %s%s%s %s%s%s ...", ic->color, icon_glyph(ic), C_RESET,
            C_BOLD, msg, C_RESET);
    fflush(stderr);
}

void mz_ttyui_task_end(int ok) {
    if (!allowed()) return;
    /* resolve the pending task on its own line (the label was printed
     * live while the task ran) */
    clear_line();
    const Icon* ic = icon_for(ok ? "ok" : "err");
    fprintf(stderr, "  %s%s%s %s%s%s\n", ic->color, icon_glyph(ic), C_RESET,
            ok ? "" : C_RED, g_task_label.c_str(), ok ? "" : C_RESET);
    g_task_label.clear();
    fflush(stderr);
}

void mz_ttyui_progress_begin(const char* label) {
    if (!allowed()) return;
    g_last_frame_ms = 0;
    g_spin_idx = 0;
    clear_line();
    fprintf(stderr, "  %s⬇%s %s%s%s",
            C_BLUE, C_RESET, C_BOLD, clip_label(label, 40).c_str(), C_RESET);
    fflush(stderr);
}

void mz_ttyui_progress_update(const char* label,
                              unsigned long long cur, unsigned long long total) {
    if (!allowed()) return;
    long long t = now_ms();
    if (g_last_frame_ms && t - g_last_frame_ms < 90) return;

    /* rolling speed/ETA window (3.17.0): keep the last few (time, bytes)
     * samples, derive the rate over the widest span available (>=400 ms),
     * and show ETA only once the rate estimate is stable. Pure arithmetic
     * on already-received samples — never blocks the download. */
    struct Sample { long long ms; unsigned long long bytes; };
    static Sample samples[16];
    static int n_samples = 0;
    static double last_speed = 0;
    if (g_last_frame_ms == 0) { n_samples = 0; last_speed = 0; }
    if (n_samples == 16) {
        for (int i = 0; i < 15; i++) samples[i] = samples[i + 1];
        n_samples = 15;
    }
    samples[n_samples].ms = t;
    samples[n_samples].bytes = cur;
    n_samples++;
    const Sample* oldest = &samples[0];
    for (int i = n_samples - 1; i >= 0; i--) {
        oldest = &samples[i];
        if (t - samples[i].ms >= 400) break;
    }
    double dt = (double)(t - oldest->ms) / 1000.0;
    if (dt >= 0.25 && cur >= oldest->bytes)
        last_speed = (double)(cur - oldest->bytes) / dt;

    g_last_frame_ms = t;
    g_spin_idx = (g_spin_idx + 1) % 10;

    char size_buf[64] = "";
    if (total > 0) {
        const int BAR = 22;
        double frac = (double)cur / (double)total;
        if (frac > 1.0) frac = 1.0;
        int filled = (int)(frac * BAR + 0.5);
        char bar[64];
        int w = 0;
        for (int i = 0; i < BAR; i++) {
            const char* cell = (i < filled) ? (g_utf8 ? "█" : "#")
                                            : (g_utf8 ? "░" : ".");
            size_t cl = strlen(cell);
            if (w + (int)cl < (int)sizeof(bar) - 1) {
                memcpy(bar + w, cell, cl);
                w += (int)cl;
            }
        }
        bar[w] = 0;
        char cur_h[24], tot_h[24];
        human_bytes(cur, cur_h, sizeof(cur_h));
        human_bytes(total, tot_h, sizeof(tot_h));
        clear_line();
        if (last_speed > 1) {
            char spd_h[24], eta_h[32] = "";
            human_bytes((unsigned long long)last_speed, spd_h, sizeof(spd_h));
            /* "2.4 MB" -> "2.4MB/s" for the compact speed column */
            char* sp = strchr(spd_h, ' ');
            if (sp) memmove(sp, sp + 1, strlen(sp));
            strcat(spd_h, "/s");
            if (frac < 1.0) {
                double rem_s = (double)(total - cur) / last_speed;
                if (rem_s > 0 && rem_s < 3600.0 * 10) {
                    long rem = (long)(rem_s + 0.5);
                    if (rem > 5999) rem = 5999; /* cap at 99:59 */
                    snprintf(eta_h, sizeof(eta_h), "  ETA %ld:%02ld",
                             rem / 60, rem % 60);
                }
            }
            fprintf(stderr,
                    "  %s⬇%s %s%s%s  %s[%s%s%s]%s %s%d%%%s %s%s/%s%s  %s%s%s%s",
                    C_BLUE, C_RESET,
                    C_BOLD, clip_label(label, 32).c_str(), C_RESET,
                    C_DIM, C_RESET, C_CYAN, bar, C_RESET,
                    C_BOLD, (int)(frac * 100.0), C_RESET,
                    C_DIM, cur_h, tot_h, C_RESET,
                    C_BLUE, spd_h, eta_h, C_RESET);
        } else {
            fprintf(stderr,
                    "  %s⬇%s %s%s%s  %s[%s%s%s]%s %s%d%%%s %s%s/%s%s",
                    C_BLUE, C_RESET,
                    C_BOLD, clip_label(label, 36).c_str(), C_RESET,
                    C_DIM, C_RESET, C_CYAN, bar, C_RESET,
                    C_BOLD, (int)(frac * 100.0), C_RESET,
                    C_DIM, cur_h, tot_h, C_RESET);
        }
    } else {
        human_bytes(cur, size_buf, sizeof(size_buf));
        const char* frame = g_utf8 ? SPIN_UTF8[g_spin_idx % 10]
                                   : SPIN_ASCII[g_spin_idx % 4];
        char spd_h[24] = "";
        if (last_speed > 1) {
            human_bytes((unsigned long long)last_speed, spd_h, sizeof(spd_h));
            char* sp = strchr(spd_h, ' ');
            if (sp) memmove(sp, sp + 1, strlen(sp));
            strcat(spd_h, "/s");
        }
        clear_line();
        fprintf(stderr, "  %s%s%s %s%s%s  %s%s%s%s%s%s%s",
                C_CYAN, frame, C_RESET,
                C_BOLD, clip_label(label, 44).c_str(), C_RESET,
                C_DIM, size_buf, C_RESET,
                spd_h[0] ? "  " : "", C_BLUE,
                spd_h[0] ? spd_h : "", C_RESET);
    }
    (void)size_buf;
    fflush(stderr);
}

void mz_ttyui_progress_end(int ok, const char* label) {
    if (!allowed()) return;
    clear_line();
    const Icon* ic = icon_for(ok ? "ok" : "err");
    fprintf(stderr, "  %s%s%s %s%s%s\n",
            ic->color, icon_glyph(ic), C_RESET,
            ok ? "" : C_RED,
            clip_label(label, 56).c_str(),
            ok ? "" : C_RESET);
    fflush(stderr);
}

/* ---------------- install summary panel + banner (3.17.0) ---------------- */

void mz_ttyui_panel_begin(const char* title) {
    if (!allowed()) return;
    clear_line();
    fprintf(stderr, "\n  %s%s%s\n",
            C_BOLD, title && title[0] ? title : "Mozhi Package Manager", C_RESET);
    fflush(stderr);
}

void mz_ttyui_panel_row(const char* label, const char* fmt, ...) {
    if (!allowed()) return;
    char value[440];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(value, sizeof(value), fmt, ap);
    va_end(ap);
    fprintf(stderr, "  %s◆%s %s%-12s%s %s%s%s\n",
            C_CYAN, C_RESET,               /* cyan diamond: active operation */
            C_DIM, label ? label : "", C_RESET,
            C_BOLD, value, C_RESET);       /* bold: names and versions */
    fflush(stderr);
}

void mz_ttyui_panel_end(void) {
    if (!allowed()) return;
    fputc('\n', stderr);
    fflush(stderr);
}

void mz_ttyui_banner(int ok, const char* fmt, ...) {
    if (!allowed()) return;
    char msg[440];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    const Icon* ic = icon_for(ok ? "ok" : "err");
    fprintf(stderr, "\n  %s%s%s %s%s%s%s\n",
            ic->color, icon_glyph(ic), C_RESET,
            ok ? C_GREEN : C_RED,
            ok ? C_BOLD : "", msg, C_RESET);
    fflush(stderr);
}

} /* extern "C" */
