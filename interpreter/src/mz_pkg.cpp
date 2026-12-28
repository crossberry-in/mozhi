/*
 * mz_pkg.cpp — installed-package resolution for `import` (see mz_pkg.h).
 */
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "mz_pkg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static char* xstrdup(const char* s) {
    size_t n = strlen(s) + 1;
    char* p = static_cast<char*>(malloc(n));
    if (p) memcpy(p, s, n);
    return p;
}

static int is_regular_file(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode);
}

static int is_dir(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode);
}

void mz_pkg_info_free(MzPkgInfo* info) {
    if (!info) return;
    free(info->name);
    free(info->version);
    free(info->root);
    free(info->entry);
    memset(info, 0, sizeof(*info));
}

/* ------------------------------------------------------------------ */
/* lenient package.toml scanning                                       */
/* ------------------------------------------------------------------ */

/* Find `key = "value"` (or 'value') anywhere in the manifest text.
 * Sections are ignored on purpose — malformed section headers must not
 * hide the keys below them. First occurrence wins. Returns a malloc'd
 * value or NULL. */
static char* manifest_get(const char* text, const char* key) {
    size_t klen = strlen(key);
    const char* p = text;
    while ((p = strstr(p, key)) != NULL) {
        /* must be at line start (allowing indent) to avoid matching
         * e.g. "license" inside "license_file" values or comments */
        const char* line_start = p;
        while (line_start > text && *(line_start - 1) != '\n') line_start--;
        const char* q = line_start;
        while (*q == ' ' || *q == '\t') q++;
        if (q != p || (*q == '#')) { p += klen; continue; }
        if (strncmp(q, key, klen) != 0) { p += klen; continue; }
        const char* eq = q + klen;
        while (*eq == ' ' || *eq == '\t') eq++;
        if (*eq != '=' || *(eq + 1) == '=') { p += klen; continue; }
        eq++;
        while (*eq == ' ' || *eq == '\t') eq++;
        if (*eq != '"' && *eq != '\'') { p += klen; continue; }
        char quote = *eq;
        const char* end = strchr(eq + 1, quote);
        if (!end) { p += klen; continue; }
        size_t vlen = (size_t)(end - (eq + 1));
        if (vlen > 512) return NULL;
        char* val = static_cast<char*>(malloc(vlen + 1));
        if (!val) return NULL;
        memcpy(val, eq + 1, vlen);
        val[vlen] = 0;
        return val;
    }
    return NULL;
}

/* Read a small text file. malloc'd NUL-terminated buffer or NULL. */
static char* read_text_file(const char* path, size_t max_bytes) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || (size_t)sz > max_bytes) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    char* buf = static_cast<char*>(malloc((size_t)sz + 1));
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;
    return buf;
}

/* Validate a manifest entry path: must be relative, stay inside the
 * package, and point at a plain source file or an MZX library container
 * (.mzx). Returns 1 when OK. */
static int entry_path_ok(const char* entry) {
    if (!entry || !entry[0]) return 0;
    if (strlen(entry) > 256) return 0;
    if (entry[0] == '/' || entry[0] == '~') return 0;
    if (strstr(entry, "..")) return 0;
    for (const char* p = entry; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == '\\') return 0;
    }
    /* only allow plausible source extensions + MZX library containers */
    static const char* exts[] = { ".mz", ".mozhi", ".mzx", NULL };
    int ok = 0;
    for (int i = 0; exts[i]; i++) {
        size_t elen = strlen(exts[i]);
        size_t n = strlen(entry);
        if (n > elen && strcmp(entry + n - elen, exts[i]) == 0) { ok = 1; break; }
    }
    return ok;
}

/* Lexical validation alone does not stop a symlink entry from escaping
 * the installed package. Check canonical boundaries before reading code
 * or manifests. Package roots themselves may be symlinks. */
static int package_file_ok(const char* root, const char* file) {
    char* real_root = realpath(root, NULL);
    char* real_file = realpath(file, NULL);
    int ok = 0;
    if (real_root && real_file) {
        size_t n = strlen(real_root);
        ok = strncmp(real_file, real_root, n) == 0 &&
             (real_root[n - 1] == '/' || real_file[n] == '/') &&
             is_regular_file(real_file);
    }
    free(real_root);
    free(real_file);
    return ok;
}

/* Fill a MzPkgInfo for the package directory `pkg_dir`. Returns 1 when a
 * usable manifest + entry file exist. Manifest filename precedence
 * (tera migration): mzpkg.toml (canonical external form), mozhi.toml
 * (canonical since v3.6), mz.toml (alias), package.toml (legacy). */
static int pkg_load_info(const char* pkg_dir, MzPkgInfo* out) {
    /* Import evaluation uses a 1024-byte path buffer; reserve entry space. */
    if (strlen(pkg_dir) > 760) return 0;
    static const char* MANIFESTS[] = {"mzpkg.toml", "mozhi.toml", "mz.toml",
                                      "package.toml", NULL};
    char* text = NULL;
    for (int i = 0; MANIFESTS[i] && !text; i++) {
        char manifest_path[2048];
        snprintf(manifest_path, sizeof(manifest_path), "%s/%s", pkg_dir,
                 MANIFESTS[i]);
        text = package_file_ok(pkg_dir, manifest_path)
            ? read_text_file(manifest_path, 64 * 1024) : NULL;
    }
    if (!text) return 0;

    memset(out, 0, sizeof(*out));
    out->name = manifest_get(text, "name");
    out->version = manifest_get(text, "version");
    /* 'entry' is the legacy key; the 3.14.0 spec calls it 'main' */
    char* entry = manifest_get(text, "entry");
    if (!entry) entry = manifest_get(text, "main");

    const char* name_for_probe = (out->name && out->name[0]) ? out->name : "mod";
    char cand[256];
    int have_entry = 0;

    if (entry && entry_path_ok(entry)) {
        snprintf(cand, sizeof(cand), "%s", entry);
        have_entry = 1;
    }
    if (!have_entry) {
        static const char* defaults[] = { "mod.mz", "main.mz", "index.mz", NULL };
        char named[256], flat_named[256];
        snprintf(named, sizeof(named), "src/%s.mz", name_for_probe);
        snprintf(flat_named, sizeof(flat_named), "%s.mz", name_for_probe);
        const char* probes[8];
        int n = 0;
        probes[n++] = "src/mod.mz";
        probes[n++] = "src/main.mz";   /* spec default entry layout */
        probes[n++] = named;
        probes[n++] = flat_named;
        for (int i = 0; defaults[i] && n < 8; i++) probes[n++] = defaults[i];
        probes[n] = NULL;
        for (int i = 0; probes[i]; i++) {
            if (!entry_path_ok(probes[i])) continue;
            char p[2304];
            snprintf(p, sizeof(p), "%s/%s", pkg_dir, probes[i]);
            if (package_file_ok(pkg_dir, p)) {
                snprintf(cand, sizeof(cand), "%s", probes[i]);
                have_entry = 1;
                break;
            }
        }
    }
    if (!have_entry) {
        /* MZX library containers: after all source probes failed, accept
         * a binary module. Source entries keep priority (backward
         * compatibility): manifest entry -> .mz probes -> <name>.mzx
         * -> manifest artifact/release filename. */
        const char* mzx_probes[4];
        int mn = 0;
        char flat_named_mzx[256], src_named_mzx[256];
        snprintf(flat_named_mzx, sizeof(flat_named_mzx), "%s.mzx", name_for_probe);
        snprintf(src_named_mzx, sizeof(src_named_mzx), "src/%s.mzx", name_for_probe);
        mzx_probes[mn++] = flat_named_mzx;
        mzx_probes[mn++] = src_named_mzx;
        char* artifact = manifest_get(text, "artifact");
        if (artifact && entry_path_ok(artifact)) mzx_probes[mn++] = artifact;
        free(artifact);
        mzx_probes[mn] = NULL;
        for (int i = 0; mzx_probes[i] && i < 3; i++) {
            char p[2304];
            snprintf(p, sizeof(p), "%s/%s", pkg_dir, mzx_probes[i]);
            if (package_file_ok(pkg_dir, p)) {
                snprintf(cand, sizeof(cand), "%s", mzx_probes[i]);
                have_entry = 1;
                break;
            }
        }
    }
    free(entry);
    free(text);

    if (!have_entry) {
        mz_pkg_info_free(out);
        return 0;
    }

    /* entry must exist inside this package */
    char full[2304];
    snprintf(full, sizeof(full), "%s/%s", pkg_dir, cand);
    if (!package_file_ok(pkg_dir, full)) {
        mz_pkg_info_free(out);
        return 0;
    }

    out->root = xstrdup(pkg_dir);
    out->entry = xstrdup(cand);
    if (!out->root || !out->entry) {
        mz_pkg_info_free(out);
        return 0;
    }
    return 1;
}

/* Probe a root without allowing a long path to be silently truncated. */
static int resolve_in_root(const char* root, const char* name, const char* alt,
                           MzPkgInfo* out) {
    char dir[2048];
    int n = snprintf(dir, sizeof(dir), "%s/%s", root, name);
    if (n > 0 && (size_t)n < sizeof(dir) && is_dir(dir) && pkg_load_info(dir, out)) return 1;
    if (alt) {
        n = snprintf(dir, sizeof(dir), "%s/%s", root, alt);
        if (n > 0 && (size_t)n < sizeof(dir) && is_dir(dir) && pkg_load_info(dir, out)) return 1;
    }
    return 0;
}

/* Like nxc's layout: find the nearest nx_modules from the importing
 * script/package directory, then walk ancestors for sibling dependencies.
 * No cwd changes or filesystem sandbox permissions are needed. */
static int resolve_nx_ancestors(const char* start, const char* name,
                                const char* alt, MzPkgInfo* out) {
    char* dir = realpath(start, NULL);
    if (!dir) return 0;
    int found = 0;
    for (;;) {
        char root[2048];
        int n = snprintf(root, sizeof(root), "%s/nx_modules", dir);
        if (n > 0 && (size_t)n < sizeof(root) && resolve_in_root(root, name, alt, out)) {
            found = 1;
            break;
        }
        /* project-local `mz install` roots along the ancestor chain */
        n = snprintf(root, sizeof(root), "%s/.pkg", dir);
        if (n > 0 && (size_t)n < sizeof(root) && resolve_in_root(root, name, alt, out)) {
            found = 1;
            break;
        }
        char* slash = strrchr(dir, '/');
        if (!slash || !slash[1]) break;
        if (slash == dir) dir[1] = 0;
        else *slash = 0;
    }
    free(dir);
    return found;
}

int mz_pkg_resolve(const char* pkg_name, MzPkgInfo* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!pkg_name || !pkg_name[0] || strlen(pkg_name) > 128) return 0;
    /* Only plain names, never paths, scopes, URLs or traversal. */
    for (const unsigned char* p = (const unsigned char*)pkg_name; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) return 0;
    }
    char alt[129];
    char alt2[129];
    const char* alt_name = NULL;
    const char* alt2_name = NULL;
    if (strchr(pkg_name, '-')) {
        /* hyphenated import name also matches underscored directories
         * (mz-http <-> mz_http) */
        snprintf(alt, sizeof(alt), "%s", pkg_name);
        for (char* p = alt; *p; p++) if (*p == '-') *p = '_';
        alt_name = alt;
    } else if (strchr(pkg_name, '_')) {
        /* underscored import name (binary modules import by their
         * [mzx] module name) also matches hyphenated package dirs:
         * import mz_http resolves the mz-http package directory */
        snprintf(alt2, sizeof(alt2), "%s", pkg_name);
        for (char* p = alt2; *p; p++) if (*p == '_') *p = '-';
        alt2_name = alt2;
    }

    /* Project-local installs from `mz install <source>` (the default
     * destination is the command directory's .pkg/; -g installs globally). */
    if (resolve_in_root("./.pkg", pkg_name, alt_name, out)) return 1;
    if (alt2_name && resolve_in_root("./.pkg", pkg_name, alt2_name, out)) return 1;
    if (resolve_in_root("./.mozhi/pkg", pkg_name, alt_name, out)) return 1;
    if (alt2_name && resolve_in_root("./.mozhi/pkg", pkg_name, alt2_name, out)) return 1;
    const char* context = mz_pkg_current_dir();
    if (context && resolve_nx_ancestors(context, pkg_name, alt_name, out)) return 1;
    if (context && alt2_name && resolve_nx_ancestors(context, pkg_name, alt2_name, out)) return 1;
    if (resolve_nx_ancestors(".", pkg_name, alt_name, out)) return 1;
    if (alt2_name && resolve_nx_ancestors(".", pkg_name, alt2_name, out)) return 1;

    /* Explicit package-root override (mz install --root, sandboxes). */
    const char* pkgroot = getenv("MOZHI_PACKAGES");
    if (pkgroot && pkgroot[0] && resolve_in_root(pkgroot, pkg_name, alt_name, out)) return 1;
    if (pkgroot && pkgroot[0] && alt2_name && resolve_in_root(pkgroot, pkg_name, alt2_name, out)) return 1;

    /* Spec-layout project-local installs (.mozhi/packages/<name>). */
    if (resolve_in_root("./.mozhi/packages", pkg_name, alt_name, out)) return 1;
    if (alt2_name && resolve_in_root("./.mozhi/packages", pkg_name, alt2_name, out)) return 1;

    const char* mzlib = getenv("MZ_LIB");
    if (mzlib && mzlib[0]) {
        char root[2048];
        int n = snprintf(root, sizeof(root), "%s/pkg", mzlib);
        if (n > 0 && (size_t)n < sizeof(root) && resolve_in_root(root, pkg_name, alt_name, out)) return 1;
        if (n > 0 && (size_t)n < sizeof(root) && alt2_name && resolve_in_root(root, pkg_name, alt2_name, out)) return 1;
        /* nxc install -d custom; MZ_LIB=custom (not just custom/pkg). */
        if (resolve_in_root(mzlib, pkg_name, alt_name, out)) return 1;
        if (alt2_name && resolve_in_root(mzlib, pkg_name, alt2_name, out)) return 1;
    }
    const char* home = getenv("HOME");
    if (home && home[0]) {
        char root[2048];
        /* Spec layout first (~/.mozhi/packages/<name>), then the legacy
         * ~/.mozhi/pkg/<name> used by earlier installers. */
        int n = snprintf(root, sizeof(root), "%s/.mozhi/packages", home);
        if (n > 0 && (size_t)n < sizeof(root) && resolve_in_root(root, pkg_name, alt_name, out)) return 1;
        if (n > 0 && (size_t)n < sizeof(root) && alt2_name && resolve_in_root(root, pkg_name, alt2_name, out)) return 1;
        n = snprintf(root, sizeof(root), "%s/.mozhi/pkg", home);
        if (n > 0 && (size_t)n < sizeof(root) && resolve_in_root(root, pkg_name, alt_name, out)) return 1;
        if (n > 0 && (size_t)n < sizeof(root) && alt2_name && resolve_in_root(root, pkg_name, alt2_name, out)) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* import-time package context                                         */
/* ------------------------------------------------------------------ */

static char g_pkg_current_dir[1024] = {0};

const char* mz_pkg_current_dir(void) {
    return g_pkg_current_dir[0] ? g_pkg_current_dir : NULL;
}

void mz_pkg_set_current_dir(const char* dir) {
    if (!dir || strlen(dir) >= sizeof(g_pkg_current_dir)) {
        g_pkg_current_dir[0] = 0;
        return;
    }
    snprintf(g_pkg_current_dir, sizeof(g_pkg_current_dir), "%s", dir);
}
