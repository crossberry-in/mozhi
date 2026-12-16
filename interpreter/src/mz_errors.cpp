/*
 * mz_errors.cpp — Universal Error Intelligence Engine (see
 * include/mz_errors.h).  Built on top of the central diagnostics
 * engine (mz_diag): nothing here replaces existing behavior, it adds
 * the unified registry, knowledge base, Error IDs, the smart
 * formatter and the local analyzer.
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "mz_errors.h"
#include "mz_history.h"

#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

/* ================================================================
 * Unified code registry + knowledge base
 * ================================================================ */
static const MzErrorInfo MZ_ERRORS_REGISTRY[] = {
    { "SRC001", "syntax error",
      "the parser met a structure it cannot understand, usually a "
      "missing delimiter, keyword or expression where the grammar "
      "expects one",
      "read the caret position, compare the line against the Mozhi "
      "grammar, and check the opener named in the reason line",
      "mozhi check <file>",
      "source" },
    { "SRC002", "unknown token",
      "a character in the source is not part of the Mozhi language, "
      "so the lexer cannot turn it into a token",
      "replace the character with the Mozhi operator; the classic "
      "case is '^', which is written '**' in Mozhi",
      "mozhi fix <file> --preview",
      "source" },
    { "TYP001", "type mismatch",
      "a value has a different type than the operation expects "
      "(for example arithmetic on strings, or indexing a number)",
      "convert explicitly with string(), int(), float() or build the "
      "value with the right literal syntax",
      NULL,
      "type" },
    { "IMP001", "import error",
      "a module could not be loaded: the file or package was not "
      "found, the path was rejected by path safety, or the imported "
      "module itself failed",
      "check the spelling of the module name, keep import paths "
      "relative (no leading '/', no '..'), and run the imported file "
      "on its own to see its own errors",
      NULL,
      "import" },
    { "BLD001", "build error",
      "the build pipeline stopped: an import failed, the entry file "
      "is missing, the output path is unusable, or the requested mode "
      "is not available in this build",
      "run 'mozhi build --mode interpreter' first to isolate the "
      "problem, and verify imports with 'mozhi check'",
      "mozhi doctor",
      "build" },
    { "RT001", "runtime error",
      "a runtime operation failed while the program was executing "
      "(division by zero, index out of range, calling a "
      "non-function, wrong argument count, ...)",
      "read the reason line for the exact failing operation and fix "
      "the value or the call site",
      NULL,
      "runtime" },
    { "RT002", "execution fuel exhausted",
      "execution exceeded the configured fuel limit",
      "Increase the fuel limit.",
      "mz run <file> --fuel 1000000000",
      "runtime" },
    { "MEM001", "memory error",
      "a memory or resource limit was hit, typically runaway "
      "recursion (stack overflow) or an allocation that exceeded the "
      "configured maximum",
      "reduce recursion depth and data sizes; for deep legitimate "
      "recursion restructure the algorithm iteratively",
      NULL,
      "memory" },
    { "ABI001", "ABI compatibility error",
      "a compiled artifact or native module was built against a "
      "different Mozhi ABI than the running interpreter",
      "rebuild the artifact with the current Mozhi version so both "
      "sides use the same ABI",
      "mozhi build --release",
      "abi" },
    { "IO001", "file I/O error",
      "a file could not be opened, read or written: missing file, "
      "missing permissions, wrong path or a full disk",
      "check that the path exists and is readable/writable by the "
      "current user",
      NULL,
      "io" },
    { "USG001", "command usage error",
      "the command line was used incorrectly: unknown subcommand, "
      "missing argument or an option that does not exist",
      "run 'mozhi help' to list commands and options",
      "mozhi help",
      "cli" },
    { "PKG001", "package error",
      "a package operation failed: installation, manifest validation, "
      "dependency resolution, Git access or package integrity",
      "read the reason line for the exact failing step; 'mz pkg verify' "
      "and 'mz info <pkg>' help diagnose installed packages",
      "mz install github:<user>/<repo>",
      "package" },
    { "RG1001", "registry usage error",
      "the registry manager (`mz i rg`) was used incorrectly: an invalid "
      "registry spec, a missing argument or an unknown subcommand",
      "registry specs look like <user>/<repo>, https://... or ./local-dir; "
      "run 'mz i rg' for the command list",
      "mz i rg add mozhi-cb/mzpkg",
      "registry" },
    { "RG1002", "registry already configured",
      "a registry with the same name or source is already configured",
      "remove the existing entry first ('mz i rg remove <name>') or pick "
      "another name with --name",
      "mz i rg list",
      "registry" },
    { "RG1003", "unknown registry",
      "no configured registry matches the given name (for remove/update)",
      "list the configured registries with 'mz i rg list'",
      "mz i rg list",
      "registry" },
    { "RG2001", "registry unreachable",
      "a registry (or the default index) could not be fetched: network "
      "error, DNS failure, timeout or a non-404 HTTP failure",
      "check the connection; `mz i rg update` refreshes cached metadata "
      "so installs and searches keep working offline",
      "mz i rg update",
      "registry" },
    { "RG2002", "registry manifest is not valid JSON",
      "the fetched registry manifest does not parse as JSON",
      "the registry author must fix the file; `mz i rg update` re-fetches "
      "once the manifest is valid",
      NULL,
      "registry" },
    { "RG2003", "invalid registry manifest",
      "the registry manifest failed schema validation: no packages array, "
      "invalid names, duplicates or missing distribution info",
      "manifests look like {\"registry\": ..., \"packages\": [...]}; each "
      "entry needs name, version (or versions) and repo/source/install",
      NULL,
      "registry" },
    { "RG2004", "registry manifest not found",
      "no mozhi-registry.json (or registry.json) exists at the configured "
      "location",
      "registries carry mozhi-registry.json at the repo root or the --path "
      "subdirectory",
      "mz i rg add mozhi-cb/mzpkg",
      "registry" },
    { "RG3001", "registry is private or token rejected",
      "the registry repository is private or the provided token was "
      "rejected (HTTP 401/403)",
      "export GITHUB_TOKEN=<token with repo read access>, or put "
      "{\"github\": \"<token>\"} in ~/.mozhi/auth.json (chmod 600); tokens "
      "are read from the environment or that file only and never stored "
      "in any repository",
      NULL,
      "registry" },
    { "RG4001", "unsafe registry removal",
      "packages are still installed from this registry, so `mz i rg remove` "
      "refused to forget it",
      "uninstall those packages first (mz uninstall <pkg>), or pass "
      "--force to keep the packages but forget the registry",
      "mz i rg remove <name> --force",
      "registry" },
    { "MZDV001", "MZX runner unavailable",
      "a live-development session targeted an .mzx program but this "
      "interpreter build has no MZX program runner available, so the "
      "binary cannot be executed safely",
      "install the experimental native toolchain and point "
      "MOZHI_MZX_RUNNER at it, or run the live session on the .mz "
      "source instead ('mz dev app.mz'); MZX library modules (.MZXL) "
      "are unaffected",
      "mz dev app.mz",
      "cli" },
};

#define MZ_ERRORS_N ((int)(sizeof(MZ_ERRORS_REGISTRY) / sizeof(MZ_ERRORS_REGISTRY[0])))

/* legacy/specific code -> unified code */
static const struct { const char* specific; const char* unified; } MZ_UNIFIED_MAP[] = {
    { "SRC001",     "SRC001" },
    { "SRC002",     "SRC002" },
    { "TYP001",     "TYP001" },
    { "IMP001",     "IMP001" },
    { "BLD001",     "BLD001" },
    { "RT001",      "RT001"  },
    { "RT002",      "RT002"  },
    { "MEM001",     "MEM001" },
    { "ABI001",     "ABI001" },
    { "IO001",      "IO001"  },
    { "USG001",     "USG001" },
    { "LEX001",     "SRC002" },
    { "LEX002",     "SRC001" },
    { "LEX003",     "SRC001" },
    { "LEX004",     "SRC001" },
    { "PARSE001",   "SRC001" },
    { "PARSE002",   "SRC001" },
    { "PARSE003",   "SRC001" },
    { "PARSE004",   "SRC001" },
    { "PARSE005",   "SRC001" },
    { "PYFR003",    "SRC001" },
    { "RUNTIME001", "TYP001" },
    { "RUNTIME002", "RT001"  },
    { "RUNTIME003", "RT001"  },
    { "RUNTIME004", "RT001"  },
    { "RUNTIME006", "MEM001" },
    { "RUNTIME007", "RT001"  },
    { "RUNTIME009", "RT001"  },
    { "RUNTIME010", "RT001"  },
    { "NAME001",    "RT001"  },
    { "NAME002",    "RT001"  },
    { "STDLIB001",  "RT001"  },
    { "IMPORT001",  "IMP001" },
    { "IMPORT002",  "IMP001" },
    { "IMPORT003",  "IMP001" },
    { "IMPORT004",  "IMP001" },
    { "MZFR001",    "IMP001" },
    { "CLI001",     "IO001"  },
    { "CLI002",     "USG001" },
    { "CLI003",     "USG001" },
    { "CLI004",     "USG001" },
    { "PKG001",     "PKG001" },
    { "PKG002",     "PKG001" },
    { "PKG003",     "PKG001" },
    { "PKG004",     "PKG001" },
    { "PKG005",     "PKG001" },
    { "PKG006",     "PKG001" },
    { "PKG007",     "PKG001" },
    { "PKG008",     "PKG001" },
    { "PKG009",     "PKG001" },
    { "PKG010",     "PKG001" },
    { "PKG011",     "PKG001" },
    { "PKG012",     "PKG001" },
    { "PKG013",     "PKG001" },
    { "PKG014",     "PKG001" },
    { "PKG015",     "PKG001" },
    { "PKG016",     "PKG001" },
    /* registry manager (`mz i rg`) — each RG code is its own family */
    { "RG1001",     "RG1001" },
    { "RG1002",     "RG1002" },
    { "RG1003",     "RG1003" },
    { "RG2001",     "RG2001" },
    { "RG2002",     "RG2002" },
    { "RG2003",     "RG2003" },
    { "RG2004",     "RG2004" },
    { "RG3001",     "RG3001" },
    { "RG4001",     "RG4001" },
};

#define MZ_UNIFIED_MAP_N ((int)(sizeof(MZ_UNIFIED_MAP) / sizeof(MZ_UNIFIED_MAP[0])))

static const MzErrorInfo* errors_lookup_exact(const char* code) {
    if (!code) return NULL;
    for (int i = 0; i < MZ_ERRORS_N; i++)
        if (strcmp(MZ_ERRORS_REGISTRY[i].code, code) == 0)
            return &MZ_ERRORS_REGISTRY[i];
    return NULL;
}

const char* mz_errors_unified(const char* code) {
    if (!code) return NULL;
    for (int i = 0; i < MZ_UNIFIED_MAP_N; i++)
        if (strcmp(MZ_UNIFIED_MAP[i].specific, code) == 0)
            return MZ_UNIFIED_MAP[i].unified;
    return NULL;
}

const MzErrorInfo* mz_errors_lookup(const char* code) {
    const MzErrorInfo* exact = errors_lookup_exact(code);
    if (exact) return exact;
    const char* u = mz_errors_unified(code);
    return u ? errors_lookup_exact(u) : NULL;
}

int mz_errors_registry_count(void) { return MZ_ERRORS_N; }

const MzErrorInfo* mz_errors_at(int i) {
    if (i < 0 || i >= MZ_ERRORS_N) return NULL;
    return &MZ_ERRORS_REGISTRY[i];
}

int mz_errors_family_members(const char* unified_code, const char** out, int cap) {
    if (!unified_code || !out || cap <= 0) return 0;
    int n = 0;
    for (int i = 0; i < MZ_UNIFIED_MAP_N && n < cap; i++)
        if (strcmp(MZ_UNIFIED_MAP[i].unified, unified_code) == 0)
            out[n++] = MZ_UNIFIED_MAP[i].specific;
    return n;
}

/* ================================================================
 * Error IDs
 * ================================================================ */

void mz_errors_assign_ids(MZDiagnostics* d) {
    if (!d) return;
    /* skip diagnostics that already carry an ID (idempotent) */
    int have = 0;
    for (int i = 0; i < d->count; i++)
        if (d->items[i].error_id[0]) have++;
    if (have == d->count) return;

    long long base = 0;
    if (mz_history_enabled()) base = mz_history_count();

    /* active (user-visible) diagnostics get the first IDs, then the
     * suppressed cascades */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < d->count; i++) {
            if (d->items[i].error_id[0]) continue;
            int suppressed = d->items[i].suppressed;
            if ((pass == 0) == suppressed) continue;
            base++;
            snprintf(d->items[i].error_id, sizeof(d->items[i].error_id),
                     "#%06lld", base);
        }
    }
}

/* ================================================================
 * Smart formatter
 * ================================================================ */

typedef struct {
    int on;
    const char* err, *warn, *info, *hint, *debug, *trace;
    const char* dim, *bold, *uline, *reset;
} SmartPal;

static void smart_pal_init(SmartPal* p, int on) {
    p->on = on;
    p->err = "\x1b[1;31m";  p->warn = "\x1b[1;33m"; p->info = "\x1b[1;36m";
    p->hint = "\x1b[1;35m"; p->debug = "\x1b[1;34m"; p->trace = "\x1b[2m";
    p->dim = "\x1b[2m"; p->bold = "\x1b[1m"; p->uline = "\x1b[4m";
    p->reset = "\x1b[0m";
    if (!on) {
        p->err = p->warn = p->info = p->hint = p->debug = p->trace = "";
        p->dim = p->bold = p->uline = p->reset = "";
    }
}

static const char* smart_sev_color(const SmartPal* p, MZSeverity sev) {
    switch (sev) {
        case MZ_SEV_ERROR:   return p->err;
        case MZ_SEV_WARNING: return p->warn;
        case MZ_SEV_INFO:    return p->info;
        case MZ_SEV_HINT:    return p->hint;
        case MZ_SEV_DEBUG:   return p->debug;
        case MZ_SEV_TRACE:   return p->trace;
    }
    return p->err;
}

static const char* smart_sev_label(MZSeverity sev) {
    /* uppercase labels for the smart layout */
    switch (sev) {
        case MZ_SEV_ERROR:   return "ERROR";
        case MZ_SEV_WARNING: return "WARNING";
        case MZ_SEV_INFO:    return "INFO";
        case MZ_SEV_HINT:    return "HINT";
        case MZ_SEV_DEBUG:   return "DEBUG";
        case MZ_SEV_TRACE:   return "TRACE";
    }
    return "ERROR";
}

/* Render the source line + caret row (tabs expanded; UTF-8 aware via
 * the same rules as the central renderer). Returns 0 when no snippet
 * could be rendered (no source / no position). */
static int smart_snippet(FILE* out, const MZDiagnostics* d,
                         const MZDiagnostic* it, const SmartPal* pal) {
    if (!d || !d->source || it->line < 1) return 0;
    const char* p = d->source;
    int cur = 1;
    while (p && *p) {
        const char* eol = strchr(p, '\n');
        int len = eol ? (int)(eol - p) : (int)strlen(p);
        if (len > 0 && p[len - 1] == '\r') len--;
        if (cur == it->line) {
            int width = d->width > 20 ? d->width : 100;
            int budget = width - 8;
            if (budget < 24) budget = 24;

            char lno[12];
            snprintf(lno, sizeof(lno), "%d", it->line);
            int gutter = (int)strlen(lno);

            /* column in display cells (count code points; tab = 4) */
            int span_cell = 0;
            {
                const unsigned char* q = (const unsigned char*)p;
                int i = 0, c = 1, w = 0;
                while (i < len && c < it->column) {
                    unsigned cpv; int n;
                    unsigned char ch = q[i];
                    if (ch < 0x80) { cpv = ch; n = 1; }
                    else if ((ch & 0xE0) == 0xC0) { cpv = ch & 0x1F; n = 2; }
                    else if ((ch & 0xF0) == 0xE0) { cpv = ch & 0x0F; n = 3; }
                    else if ((ch & 0xF8) == 0xF0) { cpv = ch & 0x07; n = 4; }
                    else { cpv = ch; n = 1; }
                    w += (cpv == '\t') ? 4 - (w % 4) : (n > 1 ? 2 : 1);
                    i += n; c++;
                }
                span_cell = w;
            }

            int lead = span_cell > 0 ? span_cell : 0;
            int span_cells = 1;
            if (it->end_column >= it->column && it->end_line == it->line)
                span_cells = it->end_column - it->column + 1;
            if (span_cells < 1) span_cells = 1;
            if (lead + span_cells > budget) span_cells = budget - lead > 1 ? budget - lead : 1;

            fprintf(out, "%s%*s %s |%s ", pal->dim, gutter, "", lno, pal->reset);
            {
                const unsigned char* q = (const unsigned char*)p;
                for (int i = 0; i < len; i++) {
                    if (q[i] == '\t') { for (int k = 0; k < 4; k++) fputc(' ', out); }
                    else fputc(q[i], out);
                }
            }
            fputc('\n', out);
            fprintf(out, "%s%*s   |%s ", pal->dim, gutter, "", pal->reset);
            if (lead > 0) fprintf(out, "%*s", lead, "");
            fprintf(out, "%s", smart_sev_color(pal, it->severity));
            for (int i = 0; i < span_cells; i++) fputc('^', out);
            fprintf(out, "%s\n", pal->reset);
            return 1;
        }
        if (!eol) break;
        p = eol + 1;
        cur++;
    }
    return 0;
}

void mz_errors_render_smart(FILE* out, const MZDiagnostics* d,
                            const MZDiagnostic* it, int color) {
    if (!out || !it) return;
    SmartPal pal;
    smart_pal_init(&pal, color);

    const MzErrorInfo* kb = mz_errors_lookup(it->code);

    fprintf(out, "%s[%s]%s %s%s: %s%s%s\n",
            smart_sev_color(&pal, it->severity), smart_sev_label(it->severity),
            pal.reset, pal.bold, it->code, it->title, pal.reset, "");

    fprintf(out, "\n%sFile:%s %s\n", pal.dim, pal.reset,
            it->file[0] ? it->file : "<input>");
    if (it->line > 0) {
        fprintf(out, "%sLine:%s %d\n", pal.dim, pal.reset, it->line);
        fprintf(out, "%sColumn:%s %d\n", pal.dim, pal.reset,
                it->column > 0 ? it->column : 1);
        smart_snippet(out, d, it, &pal);
    } else {
        fprintf(out, "%sLine:%s -\n", pal.dim, pal.reset);
    }

    const char* cause = (kb && kb->cause) ? kb->cause : it->reason;
    int cause_same = cause && it->reason[0] && strcmp(it->reason, cause) == 0;
    fprintf(out, "\n%sCause:%s\n", pal.dim, pal.reset);
    if (it->reason[0] && !cause_same) fprintf(out, "%s\n", it->reason);
    fprintf(out, "%s\n", cause ? cause : "");

    const char* sug = kb ? kb->suggestion : NULL;
    int sug_same = sug && it->help[0] && strcmp(it->help, sug) == 0;
    fprintf(out, "\n%sSuggestion:%s\n", pal.dim, pal.reset);
    if (it->help[0]) fprintf(out, "%s\n", it->help);
    if (sug && sug[0] && !sug_same) fprintf(out, "%s\n", sug);

    if (kb && kb->fix && kb->fix[0]) {
        fprintf(out, "\n%sFix:%s\n", pal.dim, pal.reset);
        fprintf(out, "%s\n", kb->fix);
    }

    if (it->related_count > 0) {
        fprintf(out, "\n%sRelated:%s ", pal.dim, pal.reset);
        for (int r = 0; r < it->related_count; r++)
            fprintf(out, "%s%s", r ? ", " : "", it->related[r]);
        fputc('\n', out);
    }

    {
        char url[512];
        fprintf(out, "\n%sDocs:%s %s%s%s\n", pal.dim, pal.reset, pal.uline,
                mz_diag_docs_url(it->code, url, sizeof(url)), pal.reset);
    }
    if (it->error_id[0])
        fprintf(out, "%sError ID:%s %s\n", pal.dim, pal.reset, it->error_id);
}

void mz_errors_render_all(FILE* out, const MZDiagnostics* d,
                          int header, int color) {
    if (!out || !d) return;
    SmartPal pal;
    smart_pal_init(&pal, color);

    int e = 0, w = 0, other = 0, sup = 0;
    for (int i = 0; i < d->count; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->suppressed) { sup++; continue; }
        if (it->severity == MZ_SEV_ERROR) e++;
        else if (it->severity == MZ_SEV_WARNING) w++;
        else other++;
    }
    if (header) {
        fprintf(out, "%s%d error(s), %d warning(s)%s%s\n",
                pal.bold, e, w, pal.reset,
                other > 0 ? " (+ other diagnostics)" : "");
        if (sup > 0)
            fprintf(out, "%s%d related diagnostic(s) grouped below their root cause%s\n",
                    pal.dim, sup, pal.reset);
        fputc('\n', out);
    }
    int printed = 0;
    for (int i = 0; i < d->count; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->suppressed) continue;
        if (printed++ > 0) fprintf(out, "\n----------------------------------------\n\n");
        mz_errors_render_smart(out, d, it, color);
    }
    if (printed == 0) fprintf(out, "%sno active diagnostics%s\n", pal.dim, pal.reset);
}

/* ================================================================
 * Local analyzer
 * ================================================================ */

static void analyze_similar(MzAnalysis* a, const MZDiagnostic* primary) {
    a->similar_summary[0] = 0;
    if (!primary || !primary->reason[0]) return;
    if (!mz_history_enabled()) return;

    MzHistoryRecord* recs = NULL;
    int n = mz_history_load_all(&recs);
    if (n <= 0) { mz_history_record_free(recs); return; }

    double best = 0.0;
    int best_i = -1;
    for (int i = 0; i < n; i++) {
        const MzHistoryRecord* r = &recs[i];
        if (strcmp(r->code, primary->code) == 0 &&
            strcmp(r->reason, primary->reason) == 0)
            continue; /* the same error is not "similar", it is the same */
        const char* cands[2] = { r->reason, r->message };
        for (int c = 0; c < 2; c++) {
            if (!cands[c][0]) continue;
            int la = (int)strlen(primary->reason), lb = (int)strlen(cands[c]);
            if (la == 0 || lb == 0) continue;
            int dist = mz_edit_distance(primary->reason, cands[c]);
            int maxlen = la > lb ? la : lb;
            double sim = 1.0 - (double)dist / (double)maxlen;
            if (sim > best) { best = sim; best_i = i; }
        }
    }
    if (best_i >= 0 && best >= 0.72) {
        const MzHistoryRecord* r = &recs[best_i];
        char when[20] = "";
        if (r->ts[0]) { memcpy(when, r->ts, 10); when[10] = 0; }
        snprintf(a->similar_summary, sizeof(a->similar_summary),
                 "similar past error %s (%s, %s%s%s): \"%s\"",
                 r->id[0] ? r->id : "#??????", r->code,
                 when, when[0] ? " " : "", r->unified, r->reason);
    }
    mz_history_record_free(recs);
}

void mz_errors_analyze(const MZDiagnostics* d, MzAnalysis* out) {
    MzAnalysis a;
    memset(&a, 0, sizeof(a));
    a.primary_index = -1;

    if (!d || d->count == 0) { *out = a; return; }

    /* active/suppressed counts + root-cause selection: the first
     * unsuppressed ERROR, preferring the earliest source position. */
    int primary = -1;
    for (int i = 0; i < d->count; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->suppressed) { a.suppressed++; continue; }
        a.active++;
        if (primary < 0 && it->severity == MZ_SEV_ERROR) primary = i;
    }
    if (primary < 0) {
        for (int i = 0; i < d->count; i++)
            if (!d->items[i].suppressed) { primary = i; break; }
    }
    a.primary_index = primary;

    if (primary >= 0) {
        const MZDiagnostic* p0 = &d->items[primary];
        snprintf(a.primary_code, sizeof(a.primary_code), "%s", p0->code);
        const char* u0 = mz_errors_unified(p0->code);
        snprintf(a.primary_unified, sizeof(a.primary_unified), "%s",
                 u0 ? u0 : p0->code);
    }

    /* grouping by unified code + dependency chain */
    {
        char seen[16][16];
        int seen_n = 0;
        char chain[256]; chain[0] = 0;
        size_t chain_len = 0;
        for (int i = 0; i < d->count; i++) {
            const MZDiagnostic* it = &d->items[i];
            if (it->suppressed) {
                if (chain_len + strlen(it->code) + 4 < sizeof(chain)) {
                    chain_len += (size_t)snprintf(chain + chain_len,
                                                  sizeof(chain) - chain_len,
                                                  "%s%s", chain_len ? " -> " : "",
                                                  it->code);
                }
                continue;
            }
            const char* u = mz_errors_unified(it->code);
            if (!u) u = it->code;
            int dup = 0;
            for (int s = 0; s < seen_n; s++)
                if (strcmp(seen[s], u) == 0) { dup = 1; break; }
            if (!dup && seen_n < 16) {
                snprintf(seen[seen_n], 16, "%s", u);
                seen_n++;
            }
        }
        a.groups = seen_n;
        for (int s = 0; s < seen_n; s++) {
            size_t room = sizeof(a.groups_csv) - strlen(a.groups_csv);
            snprintf(a.groups_csv + strlen(a.groups_csv), room,
                     "%s%s", s ? ", " : "", seen[s]);
        }
        if (primary >= 0 && chain[0]) {
            const MZDiagnostic* p = &d->items[primary];
            snprintf(a.chain, sizeof(a.chain), "%s -> %s", p->code, chain);
        }
    }

    /* context-aware suggestion for the root cause */
    if (primary >= 0) {
        const MZDiagnostic* p = &d->items[primary];
        const MzErrorInfo* kb = mz_errors_lookup(p->code);
        char buf[768];
        buf[0] = 0;
        if (kb && kb->suggestion && kb->suggestion[0]) {
            snprintf(buf, sizeof(buf), "%s", kb->suggestion);
        }
        if (kb && kb->fix && kb->fix[0]) {
            char fixline[400];
            const char* f = kb->fix;
            if (strcmp(f, "mozhi check <file>") == 0 && p->file[0])
                snprintf(fixline, sizeof(fixline), "mozhi check %s", p->file);
            else if (strcmp(f, "mozhi fix <file> --preview") == 0 && p->file[0])
                snprintf(fixline, sizeof(fixline), "mozhi fix %s --preview", p->file);
            else if (strcmp(f, "mz run <file> --fuel 1000000000") == 0 && p->file[0])
                snprintf(fixline, sizeof(fixline),
                         "mz run %s --fuel 1000000000", p->file);
            else
                snprintf(fixline, sizeof(fixline), "%s", f);
            snprintf(a.try_cmd, sizeof(a.try_cmd), "%s", fixline);
        }
        snprintf(a.suggestion, sizeof(a.suggestion), "%s", buf);
    }

    if (primary >= 0)
        analyze_similar(&a, &d->items[primary]);

    *out = a;
}

void mz_errors_render_analysis(FILE* out, const MzAnalysis* a, int color) {
    if (!out || !a) return;
    SmartPal pal;
    smart_pal_init(&pal, color);
    fprintf(out, "\n%sAnalysis:%s\n", pal.bold, pal.reset);
    if (a->primary_index < 0) {
        fprintf(out, "  nothing to analyze (no active diagnostics)\n");
        return;
    }
    fprintf(out, "  root cause: %s (%s family)\n",
            a->primary_code[0] ? a->primary_code : "?",
            a->primary_unified[0] ? a->primary_unified : "?");
    if (a->groups > 1)
        fprintf(out, "  groups:     %d distinct unified codes (%s)\n",
                a->groups, a->groups_csv);
    if (a->chain[0])
        fprintf(out, "  chain:      %s\n", a->chain);
    if (a->similar_summary[0])
        fprintf(out, "  similar:    %s\n", a->similar_summary);
    if (a->suggestion[0])
        fprintf(out, "  advice:     %s\n", a->suggestion);
    if (a->try_cmd[0])
        fprintf(out, "  try:        %s\n", a->try_cmd);
}
