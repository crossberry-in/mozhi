/*
 * mz_pkgman.cpp — package manager CLI implementation (see mz_pkgman.h).
 *
 * Scope notes (honest boundaries of this build):
 *  - Source packages (Git repos, local directories, .tar.gz archives) are
 *    fully supported: install, update, uninstall, list, info, search,
 *    create, verify, inspect, build (source format).
 *  - Library MZX artifacts (--format mzx) build and verify end to end
 *    (platform-stamped containers, checksums, install-time selection).
 *  - The package source of truth is the manifest (mzpkg.toml — the tera
 *    canonical form — then mozhi.toml, mz.toml alias, legacy
 *    package.toml); nothing from a package is ever executed at install.
 *  - tera additions: 16-check verification pipeline (`mz pkg verify
 *    --full`), MZLib registry client (`mz search` + verify/publish
 *    checks against https://mzlib.vercel.app), and `mz pkg publish`.
 */
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "mz_pkgman.h"

#include "mz_diag.h"
#include "mz_errors.h"
#include "mz_mzlib.h"
#include "mz_regcfg.h"
#include "mz_rg.h"
#include "mz_fetch.h"
#include "mz_ttyui.h"
#include "mz_version.h"
#include "mz_zip.h"
#include "mzx_abi.h"
#include "mzx_module.h"
#include "lexer.h"
#include "parser.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>

extern "C" {
#include "sha.h"
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

using std::string;
using std::vector;

/* output mode mirrors the global CLI flags (set by main via
 * mz_pkgman_set_output_mode after parse_global_flags) */
static int s_json_mode = 0;
static int s_color_mode = -1;
static int s_verbose = 0;

void mz_pkgman_set_output_mode(int json_mode, int color_mode, int verbose) {
    s_json_mode = json_mode;
    s_color_mode = color_mode;
    s_verbose = verbose;
    mz_ttyui_set_json(json_mode); /* JSON output: never draw the TTY UI */
}

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static bool file_exists(const string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}
static bool dir_exists(const string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static string read_file(const string& path, size_t max_bytes = 512 * 1024) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0 || (size_t)sz > max_bytes) { fclose(f); return ""; }
    fseek(f, 0, SEEK_SET);
    string out;
    out.resize((size_t)sz);
    size_t rd = fread(&out[0], 1, (size_t)sz, f);
    fclose(f);
    out.resize(rd);
    return out;
}

static bool write_file_atomic(const string& path, const string& content) {
    string tmp = path + ".tmp-" + std::to_string((long)getpid());
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    size_t w = fwrite(content.data(), 1, content.size(), f);
    fclose(f);
    if (w != content.size()) { unlink(tmp.c_str()); return false; }
    if (rename(tmp.c_str(), path.c_str()) != 0) { unlink(tmp.c_str()); return false; }
    return true;
}

static void mkdirs(const string& path) {
    /* create each prefix in turn; mkdir() accepts a trailing '/' */
    string cur;
    for (size_t i = 0; i < path.size(); i++) {
        cur += path[i];
        if (path[i] == '/' || i + 1 == path.size()) {
            mkdir(cur.c_str(), 0755);
        }
    }
}

static string trim(const string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

/* Package-name rule: the npm launcher's NAME_RE (^A-Za-z_][A-Za-z0-9_-]*$)
 * plus the no-trailing-dash tail. Uppercase names are legal so registry
 * packages like the demo "Random" install identically in both CLIs
 * (3.16.4; previously lowercase-only, which rejected registry packages
 * the npm launcher accepted). */
static bool valid_pkg_name(const string& n) {
    if (n.empty() || n.size() > 64) return false;
    if (!((n[0] >= 'a' && n[0] <= 'z') || (n[0] >= 'A' && n[0] <= 'Z') || n[0] == '_')) {
        return false;
    }
    for (char c : n) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) {
            return false;
        }
    }
    return n[n.size() - 1] != '-';
}

/* [mzx.exports] entry names: C-identifier style (the module's export
 * symbols are C identifiers; Mozhi-side names use the same set). */
static bool valid_mzx_export_name(const string& n) {
    if (n.empty() || n.size() > 128) return false;
    for (char c : n) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}

/* Release artifact filename: relative, [A-Za-z0-9._-], .mzx suffix.
 * (Shared by the manifest parser and the download path — kept here so
 * parse_manifest_text can validate [release.platforms] entries.) */
static bool valid_artifact_name(const string& a) {
    if (a.size() < 6 || a.size() > 128) return false;
    if (a.compare(a.size() - 4, 4, ".mzx") != 0) return false;
    if (a.find('/') != string::npos || a.find('\\') != string::npos ||
        a.find("..") != string::npos) return false;
    for (char c : a) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) {
            return false;
        }
    }
    return true;
}

/* Platform triple ([release.platforms] keys): printable ASCII, 3..23
 * chars, no whitespace or path separators — same charset the MZXL
 * container header platform field accepts (mzx_container_encode). */
static bool valid_platform_triple(const string& t) {
    if (t.size() < 3 || t.size() > 23) return false;
    for (unsigned char c : t) {
        if (c < 0x21 || c > 0x7e) return false;   /* printable, no space */
        if (c == '/' || c == '\\' || c == '"' || c == '\'' ||
            c == '`' || c == '$' || c == '<' || c == '>') return false;
    }
    return true;
}

static bool valid_semver(const string& v) {
    /* X[.Y[.Z]][-suffix]: digits and dots with optional -suffix */
    size_t dash = v.find('-');
    string core = dash == string::npos ? v : v.substr(0, dash);
    if (core.empty() || core.size() > 32) return false;
    int parts = 1;
    for (char c : core) {
        if (c == '.') { parts++; continue; }
        if (c < '0' || c > '9') return false;
    }
    return parts <= 4;
}

/* Strip any user:pass@ credential from a URL before echoing it. */
static string safe_url(const string& url) {
    size_t scheme = url.find("://");
    if (scheme == string::npos) return url;
    size_t at = url.find('@', scheme + 3);
    if (at == string::npos) return url;
    size_t slash = url.find('/', scheme + 3);
    if (slash != string::npos && slash < at) return url; /* @ inside path */
    return url.substr(0, scheme + 3) + "***@" + url.substr(at + 1);
}

/* ------------------------------------------------------------------ */
/* diagnostics                                                         */
/* ------------------------------------------------------------------ */

static void diag_setup_global(MZDiagnostics* d) {
    mz_diag_init(d);
    mz_diag_set_source(d, NULL, "<cli>");
    mz_diag_set_output_mode(d, s_json_mode, s_color_mode, s_verbose);
}

static void pkg_diag(const char* code, const string& reason, const char* help) {
    MZDiagnostics d;
    diag_setup_global(&d);
    mz_diag_emit_code(&d, code, 0, 0, 0, 0, "%s", reason.c_str());
    if (help && help[0]) mz_diag_set_help(&d, "%s", help);
    mz_diag_finalize(&d);
    mz_errors_assign_ids(&d);
    mz_diag_render(&d, stderr);
    mz_diag_free(&d);
}

/* ------------------------------------------------------------------ */
/* storage roots                                                       */
/* ------------------------------------------------------------------ */

static string mozhi_home() {
    const char* mh = getenv("MOZHI_HOME");
    if (mh && mh[0]) return string(mh);
    const char* home = getenv("HOME");
    if (home && home[0]) return string(home) + "/.mozhi";
    return ".mozhi";
}

static string packages_root() {
    const char* pr = getenv("MOZHI_PACKAGES");
    if (pr && pr[0]) return string(pr);
    return mozhi_home() + "/packages";
}

static string installed_file() { return mozhi_home() + "/installed.toml"; }
static string git_cache_root() { return mozhi_home() + "/cache/git"; }
static string registry_file() { return mozhi_home() + "/registry/registry.json"; }

/* Project-local install root: the command directory's .pkg/ — the default
 * destination of `mz install` / `mz i`. `-g` installs globally instead
 * ($MOZHI_PACKAGES or ~/.mozhi/packages). */
static string local_packages_root() { return ".pkg"; }

/* pkg.json registry path per scope: the version record behind
 * `mz pkg info` / `mz pkg list`, written automatically on every
 * install/uninstall/update. */
static string pkg_registry_file(bool global_scope) {
    return global_scope ? mozhi_home() + "/pkg.json" : "./pkg.json";
}

/* ------------------------------------------------------------------ */
/* manifest parsing (section-aware TOML subset)                        */
/* ------------------------------------------------------------------ */

struct Manifest {
    bool ok = false;
    string error;                       /* PKG002 reason when !ok */
    string name, version, description, main, type;
    vector<std::pair<string, string>> dependencies; /* name -> source spec */

    /* binary release configuration ([release] / [build] / [mzx]) —
     * all optional; a plain source package has none of these */
    bool release_enabled = false;
    string release_format;      /* "mzx" when enabled */
    string release_artifact;    /* e.g. "mz-http.mzx" */
    string release_install;     /* "binary-only" | "source" | "both" */
    bool exclude_source = false;
    /* per-platform artifacts ([release.platforms]): platform triple ->
     * artifact filename. `mz install` picks the entry matching
     * mzx_platform_id() automatically; the plain [release] artifact
     * stays the fallback for single-artifact releases. */
    vector<std::pair<string, string>> release_platforms;
    string build_language;      /* "c", "cpp", "rust", "go", ... */
    string build_workflow;      /* e.g. ".github/workflows/release.yml" */
    /* single-command build (`mz pkg build --format mzx` compiles before
     * wrapping); all optional — see build_module_library() */
    string build_cc;                /* compiler override (c/cpp) */
    vector<string> build_sources;   /* source files / single-'*' globs */
    vector<string> build_include;   /* -I directories */
    vector<string> build_flags;     /* extra toolchain flags */
    string build_output;            /* artifact override (default build/<name>.so) */
    string build_manifest;          /* cargo manifest (default Cargo.toml) */
    vector<string> build_command;   /* explicit argv override, any language */
    string mzx_module;          /* import-facing module name ("mz_http") */
    string mzx_abi;             /* "1" */
    string mzx_entry;           /* artifact filename ([mzx] entry) */
    string exports_module;      /* [exports] module (advisory) */
    /* declared exports for container metadata ([mzx.exports] name = arity;
     * arity "variadic" or a negative int means any argument count) */
    vector<std::pair<string, int>> mzx_exports;

    /* tera manifest extensions (all optional; see docs/tera/ for the
     * migration notes):
     *   [package] mozhi          — Mozhi version compatibility constraint
     *   [source]  language       — "mz" | "mixed" | implementation language
     *   [targets] architectures  — declared target architectures
     *   [registry] publish       — whether `mz pkg publish` may publish */
    string mozhi_req;
    string source_language;
    vector<string> target_archs;
    int registry_publish = -1;      /* -1 unset, 0 false, 1 true       */
    string manifest_file;           /* which manifest filename loaded  */
    bool manifest_canonical = false;/* true = mzpkg.toml (tera form)   */
};

/* Parse one unquoted/quoted scalar value starting at s. */
static bool toml_scalar(const string& line, string* out) {
    string v = trim(line);
    if (v.empty()) return false;
    if (v[0] == '"' || v[0] == '\'') {
        char q = v[0];
        size_t end = v.find(q, 1);
        if (end == string::npos) return false;
        *out = v.substr(1, end - 1);
        return true;
    }
    /* bare scalar: strip trailing comment */
    size_t hash = v.find('#');
    if (hash != string::npos) v = v.substr(0, hash);
    *out = trim(v);
    return !out->empty();
}

/* Parse a single-line TOML array of strings: ["a", "b", 'c'].
 * Minimal by design: no nested arrays, no escape sequences. */
static bool toml_string_array(const string& value, vector<string>* out) {
    string v = trim(value);
    out->clear();
    if (v.size() < 2 || v.front() != '[' || v.back() != ']') return false;
    v = v.substr(1, v.size() - 2);
    size_t i = 0;
    while (true) {
        while (i < v.size() && (v[i] == ' ' || v[i] == '\t' || v[i] == ',')) i++;
        if (i >= v.size()) return true;
        if (v[i] != '"' && v[i] != '\'') return false;
        char q = v[i++];
        string item;
        while (i < v.size() && v[i] != q) item += v[i++];
        if (i >= v.size() || item.empty()) return false;
        i++; /* closing quote */
        out->push_back(item);
    }
}

/* Strip a trailing comment (respecting quotes) from a line. */
static string strip_comment(const string& line) {
    bool in_str = false;
    char q = 0;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (in_str) { if (c == q) in_str = false; }
        else if (c == '"' || c == '\'') { in_str = true; q = c; }
        else if (c == '#') return line.substr(0, i);
    }
    return line;
}

static bool valid_entry_path(const string& p) {
    if (p.empty() || p.size() > 256) return false;
    if (p[0] == '/' || p[0] == '~') return false;
    if (p.find("..") != string::npos) return false;
    if (p.find('\\') != string::npos) return false;
    if (p.size() > 3 && p.compare(p.size() - 3, 3, ".mz") == 0) return true;
    if (p.size() > 4 && p.compare(p.size() - 4, 4, ".mzx") == 0) return true;
    return false;
}

static Manifest parse_manifest_text(const string& text, const string& src) {
    Manifest m;
    string section;
    bool have_name = false, have_version = false, have_main = false;
    int lineno = 0;

    for (size_t pos = 0; pos <= text.size(); ) {
        size_t eol = text.find('\n', pos);
        string line = text.substr(pos, eol == string::npos ? string::npos : eol - pos);
        pos = eol == string::npos ? text.size() + 1 : eol + 1;
        lineno++;
        line = trim(strip_comment(line));
        if (line.empty()) continue;

        if (line[0] == '[') {
            size_t close = line.find(']');
            if (close == string::npos) {
                m.error = src + ":" + std::to_string(lineno) + ": malformed section header";
                return m;
            }
            section = trim(line.substr(1, close - 1));
            continue;
        }

        size_t eq = line.find('=');
        if (eq == string::npos) {
            /* bare word lines are tolerated for lenient legacy manifests */
            continue;
        }
        string key = trim(line.substr(0, eq));
        string value;
        if (!toml_scalar(line.substr(eq + 1), &value)) {
            m.error = src + ":" + std::to_string(lineno) + ": key '" + key +
                      "' has no readable value";
            return m;
        }

        if (section == "package" || section == "Package") {
            if (key == "name") { m.name = value; have_name = true; }
            else if (key == "version") { m.version = value; have_version = true; }
            else if (key == "description") { m.description = value; }
            else if (key == "main" || key == "entry") { m.main = value; have_main = true; }
            else if (key == "type") { m.type = value; }
            else if (key == "mozhi") { m.mozhi_req = value; }
        } else if (section == "dependencies" || section.rfind("dependencies.", 0) == 0 ||
                   section == "build-dependencies") {
            if (key == "name" || key == "version") continue; /* junk guard */
            m.dependencies.push_back({key, value});
        } else if (section == "release") {
            if (key == "enabled") m.release_enabled = (value == "true" || value == "1");
            else if (key == "format") m.release_format = value;
            else if (key == "artifact") m.release_artifact = value;
            else if (key == "install") m.release_install = value;
            else if (key == "exclude_source") m.exclude_source = (value == "true" || value == "1");
            /* unknown release keys are ignored (forward compatibility) */
        } else if (section == "release.platforms") {
            /* flat form: <platform-triple> = "<artifact>.mzx" */
            m.release_platforms.push_back({key, value});
        } else if (section.rfind("release.platforms.", 0) == 0) {
            /* subtable form: [release.platforms.<triple>] artifact = "..." */
            if (key == "artifact") {
                m.release_platforms.push_back({section.substr(18), value});
            }
            /* other keys inside a platform subtable are ignored */
        } else if (section == "build") {
            if (key == "language") m.build_language = value;
            else if (key == "workflow") m.build_workflow = value;
            else if (key == "cc") m.build_cc = value;
            else if (key == "output") m.build_output = value;
            else if (key == "manifest") m.build_manifest = value;
            else if (key == "sources" || key == "include" ||
                     key == "flags" || key == "build_command") {
                vector<string> arr;
                if (!toml_string_array(value, &arr)) {
                    m.error = src + ":" + std::to_string(lineno) +
                              ": [build] " + key + " must be a single-line "
                              "array of strings like [\"module/*.c\"]";
                    return m;
                }
                if (key == "sources") m.build_sources = arr;
                else if (key == "include") m.build_include = arr;
                else if (key == "flags") m.build_flags = arr;
                else m.build_command = arr;
            }
            /* unknown build keys are ignored (forward compatibility) */
        } else if (section == "mzx") {
            if (key == "module") m.mzx_module = value;
            else if (key == "abi") m.mzx_abi = value;
            else if (key == "entry") m.mzx_entry = value;
        } else if (section == "mzx.exports") {
            int arity = -1;
            if (value == "variadic" || value == "*") {
                arity = -1;
            } else {
                try { arity = std::stoi(value); } catch (...) { arity = -2; }
            }
            if (arity == -2) {
                m.error = src + ":" + std::to_string(lineno) +
                          ": [mzx.exports] arity for '" + key +
                          "' must be an integer or \"variadic\"";
                return m;
            }
            m.mzx_exports.push_back({key, arity});
        } else if (section == "exports") {
            if (key == "module") m.exports_module = value;
        } else if (section == "source") {
            /* tera: [source] language = "mz" | "mixed" (informational —
             * declares whether native/ implementation sources exist) */
            if (key == "language") m.source_language = value;
        } else if (section == "targets") {
            /* tera: [targets] architectures = ["x86_64", "aarch64"] */
            if (key == "architectures") {
                vector<string> arr;
                if (!toml_string_array(value, &arr)) {
                    m.error = src + ":" + std::to_string(lineno) +
                              ": [targets] architectures must be a "
                              "single-line array of strings like "
                              "[\"x86_64\", \"aarch64\"]";
                    return m;
                }
                m.target_archs = arr;
            }
        } else if (section == "registry") {
            /* tera: [registry] publish = true — `mz pkg publish` refuses
             * to publish a package that explicitly declares false */
            if (key == "publish")
                m.registry_publish =
                    (value == "true" || value == "1") ? 1 : 0;
        }
    }

    if (!have_name || !valid_pkg_name(m.name)) {
        /* PKG002 reason stays intentionally generic; the help carries the
         * exact rule (npm NAME_RE parity since 3.16.4). */
        m.error = "manifest is missing a valid [package] name "
                  "(letters, digits, '-' and '_', must not start with a digit, 1-64 chars)";
        return m;
    }
    if (!have_version || !valid_semver(m.version)) {
        m.error = "manifest is missing a valid [package] version "
                  "(semantic version like 1.0.0)";
        return m;
    }
    if (!have_main) {
        /* default entry, matching the import resolver's probes */
        m.main = "src/main.mz";
        have_main = true;
    }
    if (!valid_entry_path(m.main)) {
        m.error = "manifest [package] main entry '" + m.main +
                  "' must be a relative .mz path (or .mzx library container) "
                  "inside the package";
        return m;
    }
    if (!m.type.empty() && m.type != "library" && m.type != "executable") {
        m.error = "manifest [package] type must be 'library' or 'executable' (got '" +
                  m.type + "')";
        return m;
    }
    for (auto& dep : m.dependencies) {
        if (!valid_pkg_name(dep.first)) {
            m.error = "manifest [dependencies] entry '" + dep.first +
                      "' is not a valid package name";
            return m;
        }
    }

    /* [build] single-command configuration sanity. Paths are relative
     * to the package directory; ".." is allowed to reach an SDK checkout
     * but absolute paths are not. The toolchain runs only from the
     * explicit `mz pkg build` developer command — installation never
     * compiles anything. */
    {
        const string* scalars[] = { &m.build_cc, &m.build_output, &m.build_manifest };
        for (const string* p : scalars) {
            if (!p->empty() && (*p)[0] == '/') {
                m.error = "manifest [build] paths must be relative to the "
                          "package directory (got '" + *p + "')";
                return m;
            }
        }
        const vector<string>* arrays[] = { &m.build_sources, &m.build_include,
                                           &m.build_flags, &m.build_command };
        for (const vector<string>* arr : arrays) {
            if (arr->size() > 256) {
                m.error = "manifest [build] arrays allow at most 256 entries";
                return m;
            }
            for (const string& item : *arr) {
                if (item.empty()) {
                    m.error = "manifest [build] arrays must not contain "
                              "empty entries";
                    return m;
                }
                if (item[0] == '/') {
                    m.error = "manifest [build] entry '" + item +
                              "' must be relative to the package directory";
                    return m;
                }
            }
        }
    }

    /* binary release validation ([release]/[build]/[mzx]) */
    if (m.release_enabled || !m.mzx_module.empty() || !m.mzx_exports.empty()) {
        if (!m.release_enabled) {
            m.error = "manifest declares [mzx]/[mzx.exports] but [release] "
                      "enabled is not true";
            return m;
        }
        if (m.release_format != "mzx") {
            m.error = "manifest [release] format must be \"mzx\" (got '" +
                      (m.release_format.empty() ? string("(missing)") : m.release_format) +
                      "')";
            return m;
        }
        if (!m.release_install.empty() && m.release_install != "binary-only" &&
            m.release_install != "source" && m.release_install != "both") {
            m.error = "manifest [release] install must be \"binary-only\", "
                      "\"source\" or \"both\" (got '" + m.release_install + "')";
            return m;
        }
        if (m.mzx_module.empty() || m.mzx_module.find('-') != string::npos) {
            m.error = "manifest [mzx] module must be the import-facing module "
                      "name (letters, digits, '_', max 128 chars, e.g. "
                      "mz_http)";
            return m;
        }
        /* [mzx] abi: "1" = plain v1 exports; "2" = MZX_ABI_LATEST (the
         * module uses the v2 host API, e.g. dynamic Mozhi callbacks).
         * Newer values are rejected — the container would be unloadable
         * by this runtime. The stamp is informational: the loader binds
         * by the descriptor's abi at import. */
        if (!m.mzx_abi.empty() && m.mzx_abi != "1" && m.mzx_abi != "2") {
            m.error = "manifest [mzx] abi must be \"1\" or \"2\" (the ABI "
                      "levels this runtime implements)";
            return m;
        }
        if (m.mzx_exports.empty()) {
            m.error = "manifest [mzx.exports] must declare at least one "
                      "exported function";
            return m;
        }
        if (m.mzx_exports.size() > 128) {
            m.error = "manifest [mzx.exports] declares more than 128 exports";
            return m;
        }
        for (auto& ex : m.mzx_exports) {
            if (!valid_mzx_export_name(ex.first)) {
                m.error = "manifest [mzx.exports] entry '" + ex.first +
                          "' is not a valid export name (letters, digits, "
                          "'_', max 128 chars)";
                return m;
            }
            if (ex.second < -1 || ex.second > 64) {
                m.error = "manifest [mzx.exports] arity for '" + ex.first +
                          "' out of range (-1 = variadic, 0..64)";
                return m;
            }
        }
    }

    /* [release.platforms] validation: each platform triple must look like
     * a container platform id (printable ASCII, max 23 chars — the MZXL
     * header field width) and each artifact a bare '<name>.mzx'. */
    if (!m.release_platforms.empty()) {
        if (m.release_platforms.size() > 32) {
            m.error = "manifest [release.platforms] allows at most 32 "
                      "platform entries";
            return m;
        }
        for (auto& p : m.release_platforms) {
            if (!valid_platform_triple(p.first)) {
                m.error = "manifest [release.platforms] key '" + p.first +
                          "' is not a platform triple (expected ids like "
                          "linux-x86_64, linux-aarch64, darwin-arm64)";
                return m;
            }
            if (!valid_artifact_name(p.second)) {
                m.error = "manifest [release.platforms] artifact for '" +
                          p.first + "' must be a bare '<name>.mzx' filename";
                return m;
            }
            for (auto& prev : m.release_platforms) {
                if (&prev == &p) break;
                if (prev.first == p.first) {
                    m.error = "manifest [release.platforms] declares '" +
                              p.first + "' more than once";
                    return m;
                }
            }
        }
    }

    /* tera: [package] mozhi compatibility constraint. The requirement is
     * a dotted numeric family ("3.20", "3.20.0"); the runtime satisfies
     * it when every numeric segment the requirement spells out matches
     * ("3.20" matches 3.20.0 and 3.20.0-tera; neither 3.21.0 nor 3.19.x
     * satisfy it). A ">=" prefix switches the last spelled-out segment
     * to ">=". This keeps the pinned 3.20.0 baseline authoritative.
     * Unsatifiable manifests are PKG002 — the same code path as every
     * other structural manifest error. */
    if (!m.mozhi_req.empty()) {
        string req = m.mozhi_req;
        bool at_least = false;
        if (req.rfind(">=", 0) == 0) { req = req.substr(2); at_least = true; }
        long rseg[4] = {0, 0, 0, 0};
        int rcount = 0;
        bool bad = false;
        {
            string tok;
            for (size_t i = 0; i <= req.size(); i++) {
                char c = i < req.size() ? req[i] : '.';
                if (c == '.') {
                    if (tok.empty()) { bad = true; break; }
                    if (rcount >= 4) { bad = true; break; }
                    char* endp = NULL;
                    long v = strtol(tok.c_str(), &endp, 10);
                    if (!endp || *endp != 0) { bad = true; break; }
                    rseg[rcount++] = v;
                    tok.clear();
                } else if (c >= '0' && c <= '9') {
                    tok.push_back(c);
                } else if (c == '-' && !tok.empty()) {
                    /* prerelease suffix ("-tera", "-alpha.1", ...): the
                     * numeric family ends here; anything after the dash
                     * does not take part in the family comparison */
                    if (rcount < 4) rseg[rcount++] = strtol(tok.c_str(), NULL, 10);
                    tok.clear();
                    break;
                } else { bad = true; break; }
            }
        }
        long tseg[4] = {0, 0, 0, 0};
        int tcount = 0;
        if (!bad) {
            string tok;
            string rt = MOZHI_VERSION;
            for (size_t i = 0; i <= rt.size() && tcount < 4; i++) {
                char c = i < rt.size() ? rt[i] : '.';
                if (c == '.') {
                    if (!tok.empty()) tseg[tcount++] = strtol(tok.c_str(), NULL, 10);
                    tok.clear();
                } else if (c >= '0' && c <= '9') {
                    tok.push_back(c);
                } else {
                    /* prerelease suffix: flush the pending numeric
                     * segment, then stop — the suffix takes no part in
                     * the family comparison */
                    if (!tok.empty() && tcount < 4)
                        tseg[tcount++] = strtol(tok.c_str(), NULL, 10);
                    tok.clear();
                    break;
                }
            }
        }
        bool ok = !bad && rcount > 0 && tcount >= rcount;
        if (ok) {
            for (int i = 0; i < rcount; i++) {
                if (i == rcount - 1 && at_least) ok = tseg[i] >= rseg[i];
                else if (tseg[i] != rseg[i]) ok = false;
                if (!ok) break;
            }
        }
        if (!ok) {
            m.error = "manifest requires Mozhi " + m.mozhi_req +
                      " but this runtime is " + MOZHI_VERSION +
                      " (pin the manifest to the version family it was "
                      "built and tested against)";
            return m;
        }
    }

    /* tera: [targets] architectures must use known ids (arm64 is
     * accepted as the aarch64 alias and normalized at parse time) */
    for (auto& a : m.target_archs) {
        string v;
        for (char c : a) v.push_back((char)tolower((unsigned char)c));
        if (v == "arm64") continue; /* alias — normalized by consumers   */
        if (v != "x86_64" && v != "aarch64" && v != "riscv64") {
            m.error = "manifest [targets] architectures entry '" + a +
                      "' is not a supported architecture id (x86_64, "
                      "aarch64 [arm64 alias], riscv64)";
            return m;
        }
    }

    m.ok = true;
    return m;
}

static Manifest load_manifest(const string& dir) {
    /* Manifest filename precedence (tera migration, fully backwards
     * compatible): mzpkg.toml (canonical external-package form) ->
     * mozhi.toml (in-repo canonical since 3.6) -> mz.toml (accepted
     * alias) -> package.toml (legacy). The loaded filename is recorded
     * on the Manifest so reports can state which form was used. */
    static const char* NAMES[] = {"mzpkg.toml", "mozhi.toml", "mz.toml",
                                  "package.toml", NULL};
    for (int i = 0; NAMES[i]; i++) {
        string text = read_file(dir + "/" + NAMES[i]);
        if (!text.empty()) {
            Manifest m = parse_manifest_text(text, dir + "/" + NAMES[i]);
            m.manifest_file = NAMES[i];
            m.manifest_canonical = (i == 0);
            return m;
        }
    }
    Manifest m;
    m.error = dir + ": no package manifest found (searched mzpkg.toml, "
              "mozhi.toml, mz.toml and package.toml; a package needs a "
              "[package] section with name, version and entry — main "
              "accepted)";
    return m;
}

/* ------------------------------------------------------------------ */
/* install registry (pkg.json, both scopes)                            */
/* ------------------------------------------------------------------ */
/* Every install/uninstall/update registers the package in a pkg.json
 * file that lives next to the packages it manages:
 *
 *   local  (default):  <cwd>/pkg.json      packages in <cwd>/.pkg/
 *   global (-g):       ~/.mozhi/pkg.json   packages in ~/.mozhi/packages/
 *                                          ($MOZHI_PACKAGES overrides)
 *
 * Format:
 * {
 *   "version": 1,
 *   "scope": "local" | "global",
 *   "generator": "mz install (Mozhi x.y.z)",
 *   "packages": [
 *     {"name":"math","version":"1.0.0","source":"github:...",
 *      "repo":"https://...","ref":"v1.0.0","commit":"<sha>",
 *      "installed_at":"2026-12-09T00:00:00Z"}
 *   ]
 * }
 *
 * Global scope additionally mirrors the entries into the legacy
 * ~/.mozhi/installed.toml so older tooling keeps working. */

struct InstalledEntry {
    string name, version, source, repo, ref, commit, installed_at;
};

/* Escape a string as a JSON string body (values written here come from
 * validated names/semvers, but sources can be arbitrary local paths). */
static string json_escape(const string& s) {
    string out;
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof(b), "\\u%04x", (unsigned char)c);
                    out += b;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

/* Pull the string value of "key" out of a JSON object body (lenient
 * scanner for the registry file we wrote ourselves). */
static bool json_string_field(const string& obj, const string& key, string* out) {
    string needle = "\"" + key + "\"";
    size_t p = obj.find(needle);
    if (p == string::npos) return false;
    p = obj.find(':', p + needle.size());
    if (p == string::npos) return false;
    p++;
    while (p < obj.size() && (obj[p] == ' ' || obj[p] == '\t')) p++;
    if (p >= obj.size() || obj[p] != '"') return false;
    size_t end = p + 1;
    while (end < obj.size() && obj[end] != '"') {
        if (obj[end] == '\\') end++;
        end++;
    }
    if (end >= obj.size()) return false;
    string val = obj.substr(p + 1, end - p - 1);
    string un;
    for (size_t i = 0; i < val.size(); i++) {
        if (val[i] == '\\' && i + 1 < val.size()) {
            char c = val[i + 1];
            if (c == 'n') { un += '\n'; i++; continue; }
            if (c == 't') { un += '\t'; i++; continue; }
            if (c == 'r') { un += '\r'; i++; continue; }
            un += c; i++; continue;
        }
        un += val[i];
    }
    *out = un;
    return true;
}

static vector<InstalledEntry> parse_pkg_json(const string& text) {
    vector<InstalledEntry> out;
    size_t pk = text.find("\"packages\"");
    if (pk == string::npos) return out;
    size_t arr = text.find('[', pk);
    if (arr == string::npos) return out;
    size_t pos = arr + 1;
    while (pos < text.size()) {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\n' ||
               text[pos] == '\r' || text[pos] == '\t' || text[pos] == ',')) pos++;
        if (pos >= text.size() || text[pos] == ']') break;
        if (text[pos] != '{') break;
        int depth = 0;
        bool in_str = false;
        size_t end = pos;
        for (; end < text.size(); end++) {
            char c = text[end];
            if (in_str) {
                if (c == '\\') end++;
                else if (c == '"') in_str = false;
            } else if (c == '"') in_str = true;
            else if (c == '{') depth++;
            else if (c == '}') { depth--; if (depth == 0) break; }
        }
        string obj = text.substr(pos, end - pos + 1);
        InstalledEntry e;
        json_string_field(obj, "name", &e.name);
        json_string_field(obj, "version", &e.version);
        json_string_field(obj, "source", &e.source);
        json_string_field(obj, "repo", &e.repo);
        json_string_field(obj, "ref", &e.ref);
        json_string_field(obj, "commit", &e.commit);
        json_string_field(obj, "installed_at", &e.installed_at);
        if (!e.name.empty()) out.push_back(e);
        pos = end + 1;
    }
    return out;
}

static string render_pkg_json(const vector<InstalledEntry>& list, bool global_scope) {
    string out;
    out += "{\n";
    out += "  \"version\": 1,\n";
    out += "  \"scope\": \"" + string(global_scope ? "global" : "local") + "\",\n";
    out += "  \"generator\": \"mz install (Mozhi " MOZHI_VERSION ")\",\n";
    out += "  \"packages\": [\n";
    for (size_t i = 0; i < list.size(); i++) {
        const InstalledEntry& e = list[i];
        out += "    {\"name\": \"" + json_escape(e.name) + "\", ";
        out += "\"version\": \"" + json_escape(e.version) + "\", ";
        out += "\"source\": \"" + json_escape(e.source) + "\"";
        if (!e.repo.empty()) out += ", \"repo\": \"" + json_escape(e.repo) + "\"";
        if (!e.ref.empty()) out += ", \"ref\": \"" + json_escape(e.ref) + "\"";
        if (!e.commit.empty()) out += ", \"commit\": \"" + json_escape(e.commit) + "\"";
        out += ", \"installed_at\": \"" + json_escape(e.installed_at) + "\"}";
        if (i + 1 < list.size()) out += ",";
        out += "\n";
    }
    out += "  ]\n}\n";
    return out;
}

/* Legacy installed.toml parser (global scope fallback on upgrade). */
static vector<InstalledEntry> parse_installed_toml(const string& text) {
    vector<InstalledEntry> out;
    InstalledEntry cur;
    bool in_pkg = false;
    for (size_t pos = 0; pos <= text.size(); ) {
        size_t eol = text.find('\n', pos);
        string line = text.substr(pos, eol == string::npos ? string::npos : eol - pos);
        pos = eol == string::npos ? text.size() + 1 : eol + 1;
        line = trim(strip_comment(line));
        if (line.empty()) continue;
        if (line[0] == '[') {
            if (in_pkg && !cur.name.empty()) out.push_back(cur);
            cur = InstalledEntry();
            in_pkg = (line.find("[[package]]") != string::npos);
            continue;
        }
        size_t eq = line.find('=');
        if (eq == string::npos || !in_pkg) continue;
        string key = trim(line.substr(0, eq));
        string value;
        if (!toml_scalar(line.substr(eq + 1), &value)) continue;
        if (key == "name") cur.name = value;
        else if (key == "version") cur.version = value;
        else if (key == "source") cur.source = value;
        else if (key == "repo") cur.repo = value;
        else if (key == "ref") cur.ref = value;
        else if (key == "commit") cur.commit = value;
        else if (key == "installed_at") cur.installed_at = value;
    }
    if (in_pkg && !cur.name.empty()) out.push_back(cur);
    return out;
}

/* Load the registry of one scope. Global falls back to the legacy
 * installed.toml when pkg.json does not exist yet (3.14.0-alpha.1
 * installs), so pre-existing packages keep working after an upgrade. */
static vector<InstalledEntry> load_records(bool global_scope) {
    string text = read_file(pkg_registry_file(global_scope));
    if (!text.empty()) return parse_pkg_json(text);
    vector<InstalledEntry> out;
    if (global_scope) {
        string legacy = read_file(installed_file());
        if (!legacy.empty()) out = parse_installed_toml(legacy);
    }
    return out;
}

static bool save_records(const vector<InstalledEntry>& list, bool global_scope) {
    if (!write_file_atomic(pkg_registry_file(global_scope),
                           render_pkg_json(list, global_scope))) return false;
    if (!global_scope) return true;
    /* legacy mirror so ~/.mozhi/installed.toml keeps working */
    string out;
    out += "# Mozhi installed packages — maintained by 'mz install'/'mz uninstall'.\n";
    out += "# Canonical registry: ~/.mozhi/pkg.json. Do not edit while a package operation runs.\n";
    for (auto& e : list) {
        out += "[[package]]\n";
        out += "name = \"" + e.name + "\"\n";
        out += "version = \"" + e.version + "\"\n";
        out += "source = \"" + e.source + "\"\n";
        if (!e.repo.empty()) out += "repo = \"" + e.repo + "\"\n";
        out += "ref = \"" + e.ref + "\"\n";
        if (!e.commit.empty()) out += "commit = \"" + e.commit + "\"\n";
        out += "installed_at = \"" + e.installed_at + "\"\n\n";
    }
    mkdirs(mozhi_home());
    return write_file_atomic(installed_file(), out);
}

static string now_iso() {
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    char buf[40];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    return buf;
}

/* ------------------------------------------------------------------ */
/* child process plumbing (never a shell)                              */
/* ------------------------------------------------------------------ */

static void devnull_stderr_child(void) {
    int fd = open("/dev/null", O_WRONLY);
    if (fd >= 0) { dup2(fd, 2); if (fd != 2) close(fd); }
}

static void devnull_all_child(void) {
    int rfd = open("/dev/null", O_RDONLY);
    int wfd = open("/dev/null", O_WRONLY);
    if (rfd >= 0) { dup2(rfd, 0); if (rfd != 0) close(rfd); }
    if (wfd >= 0) { dup2(wfd, 1); dup2(wfd, 2); if (wfd > 2) close(wfd); }
}

static unsigned long long dir_tree_size(const string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return 0;
    if (S_ISLNK(st.st_mode)) return 0;
    if (!S_ISDIR(st.st_mode)) return (unsigned long long)st.st_size;
    unsigned long long total = 0;
    DIR* d = opendir(path.c_str());
    if (!d) return 0;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        total += dir_tree_size(path + "/" + e->d_name);
    }
    closedir(d);
    return total;
}

/* ------------------------------------------------------------------ */
/* git plumbing (execvp only — never a shell)                          */
/* ------------------------------------------------------------------ */

static string run_capture(const vector<string>& args, int* rc_out = NULL) {
    int fds[2];
    if (pipe(fds) != 0) return "";
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return ""; }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], 1);
        close(fds[1]);
        vector<char*> argv;
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(NULL);
        devnull_stderr_child();
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(fds[1]);
    string out;
    char buf[4096];
    ssize_t n;
    while ((n = read(fds[0], buf, sizeof(buf))) > 0) out.append(buf, (size_t)n);
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    int rc = (WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
    if (rc_out) *rc_out = rc;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

static bool git_available() {
    int rc = 0;
    run_capture({"git", "--version"}, &rc);
    return rc == 0;
}

/* Characters that must never appear in a Git URL argument. */
static bool url_chars_ok(const string& url) {
    if (url.empty() || url.size() > 512) return false;
    for (unsigned char c : url) {
        if (c < 0x20 || c == 0x7f) return false;
        if (c == '\'' || c == '"' || c == '\\' || c == '`') return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* source spec parsing                                                 */
/* ------------------------------------------------------------------ */

struct PkgSource {
    string raw;
    bool is_local = false;
    string local_path;      /* local dir or .tar.gz */
    string repo_url;        /* https git URL for remote sources */
    string ref;             /* tag / branch / commit */
    string ref_kind;        /* "tag" | "branch" | "commit" | "" */
    string display;         /* credential-free display form */
    string identity;        /* normalized form used for conflict checks */
};

static string github_url(const string& user, const string& repo) {
    return "https://github.com/" + user + "/" + repo + ".git";
}

/* cache key: FNV-1a of url + ref — stable, no external hash dep */
static string git_cache_key(const PkgSource& src) {
    unsigned long long h = 1469598103934665603ULL;
    string key_src = src.repo_url + "|" + src.ref_kind + "|" + src.ref + "|v1";
    for (unsigned char c : key_src) { h ^= c; h *= 1099511628211ULL; }
    char hex[32];
    snprintf(hex, sizeof(hex), "%016llx", h);
    return string(hex);
}

/* The cache directory for one source. The URL is also recorded in a
 * .cache-url marker file so humans can see what an entry belongs to. */
static string git_cache_dir_for(const PkgSource& src) {
    return git_cache_root() + "/" + git_cache_key(src);
}

static bool looks_like_commit(const string& s) {
    if (s.size() < 7 || s.size() > 40) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

static bool parse_source(const string& raw, PkgSource* out, string* err) {
    out->raw = raw;
    string s = raw;

    /* @user/repo shorthand: same meaning as github:user/repo (the form
     * used by the binary release docs; scope-like prefix, not a path) */
    if (s.rfind("@", 0) == 0 && s.find('/', 1) != string::npos) {
        string mapped = "github:" + s.substr(1);
        return parse_source(mapped, out, err);
    }

    /* local path: contains '/', './', '~' or ends with a known archive ext */
    if (s.rfind("./", 0) == 0 || s.rfind("/", 0) == 0 ||
        s.rfind("../", 0) == 0 || s.rfind("~/", 0) == 0 ||
        s == "." || s == ".." ||           /* bare relative dirs: mz i . */
        (s.find(".tar.gz") == s.size() - 7 && s.size() > 7) ||
        (s.rfind(".tgz") == s.size() - 4 && s.size() > 4) ||
        (s.rfind(".zip") == s.size() - 4 && s.size() > 4)) {
        out->is_local = true;
        out->local_path = s;
        out->display = s;
        return true;
    }

    string ref;
    size_t hash = s.find('#');
    if (hash != string::npos) {
        ref = s.substr(hash + 1);
        s = s.substr(0, hash);
        out->ref = ref;
        out->ref_kind = looks_like_commit(ref) ? "commit" : "branch";
    }
    size_t at = s.find('@');
    if (at != string::npos && out->ref.empty()) {
        ref = s.substr(at + 1);
        s = s.substr(0, at);
        out->ref = ref;
        out->ref_kind = "tag";
    }

    if (s.rfind("github:", 0) == 0) {
        string path = s.substr(7); /* user/repo */
        size_t slash = path.find('/');
        if (slash == string::npos || slash == 0 || slash + 1 >= path.size() ||
            path.find('/', slash + 1) != string::npos) {
            *err = "invalid GitHub shorthand '" + raw +
                   "' (expected github:<user>/<repo>)";
            return false;
        }
        out->repo_url = github_url(path.substr(0, slash), path.substr(slash + 1));
        out->display = "github:" + path +
                       (out->ref.empty() ? "" :
                        (out->ref_kind == "tag" ? "@" + out->ref : "#" + out->ref));
        return true;
    }

    if (s.rfind("git+https://", 0) == 0) {
        s = s.substr(4); /* strip git+ */
    }
    if (s.rfind("https://", 0) == 0) {
        if (!url_chars_ok(s) || s.size() < 10 || s.find('/', 8) == string::npos) {
            *err = "invalid Git URL '" + raw + "'";
            return false;
        }
        out->repo_url = s;
        out->display = s + (out->ref.empty() ? "" :
                            (out->ref_kind == "tag" ? "@" + out->ref : "#" + out->ref));
        return true;
    }
    if (s.rfind("http://", 0) == 0 || s.rfind("ssh://", 0) == 0 ||
        s.rfind("git://", 0) == 0) {
        *err = "unsupported Git transport in '" + raw +
               "' (use https:// or the github:<user>/<repo> shorthand)";
        return false;
    }

    /* plain word: an installed-name or shorthand the user mistyped */
    *err = "cannot parse package source '" + raw +
           "' (try github:<user>/<repo>, https://…git or ./local-dir)";
    return false;
}

/* Normalized identity for conflict detection: './pkgA' and
 * '/tmp/x/pkgA' are the same package; git identity is url+ref. */
static string source_identity(const PkgSource& src) {
    if (src.is_local) {
        char* real = realpath(src.local_path.c_str(), NULL);
        string id = real ? string(real) : src.local_path;
        free(real);
        return "local:" + id;
    }
    return "git:" + src.repo_url + "@" + src.ref_kind + ":" + src.ref;
}

/* ------------------------------------------------------------------ */
/* safe tree copy (no shell, symlinks rejected)                        */
/* ------------------------------------------------------------------ */

static bool copy_tree(const string& src, const string& dst, string* err,
                      int* file_count = NULL) {
    struct stat st;
    if (lstat(src.c_str(), &st) != 0) { *err = "missing " + src; return false; }
    if (S_ISLNK(st.st_mode)) { *err = "symlink in package tree: " + src; return false; }
    if (S_ISDIR(st.st_mode)) {
        mkdirs(dst);
        DIR* d = opendir(src.c_str());
        if (!d) { *err = "cannot open " + src; return false; }
        struct dirent* e;
        bool ok = true;
        while ((e = readdir(d)) != NULL && ok) {
            if (strcmp(e->d_name, ".git") == 0) continue; /* never ship VCS */
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            ok = copy_tree(src + "/" + e->d_name, dst + "/" + e->d_name, err, file_count);
        }
        closedir(d);
        return ok;
    }
    if (!S_ISREG(st.st_mode)) { *err = "unsupported file type: " + src; return false; }
    if (st.st_size > 8L * 1024 * 1024) { *err = "file exceeds the 8 MiB package limit: " + src; return false; }
    FILE* in = fopen(src.c_str(), "rb");
    if (!in) { *err = "cannot read " + src; return false; }
    FILE* of = fopen(dst.c_str(), "wb");
    if (!of) { fclose(in); *err = "cannot write " + dst; return false; }
    char buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, of) != n) { ok = false; break; }
    }
    fclose(in);
    fclose(of);
    if (!ok) unlink(dst.c_str());
    if (file_count && ok) (*file_count)++;
    return ok;
}

static bool remove_tree(const string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return true;
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(path.c_str());
        if (!d) return false;
        struct dirent* e;
        bool ok = true;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            ok = remove_tree(path + "/" + e->d_name) && ok;
        }
        closedir(d);
        return rmdir(path.c_str()) == 0 && ok;
    }
    return unlink(path.c_str()) == 0;
}

/* ------------------------------------------------------------------ */
/* install engine                                                      */
/* ------------------------------------------------------------------ */

struct InstallCtx {
    bool force = false;
    bool update_mode = false;
    bool global_scope = false;          /* -g: ~/.mozhi/packages, else <cwd>/.pkg */
    string root;                        /* install destination (packages root) */
    int depth = 0;
    vector<string> chain;               /* dependency chain for cycle detection */
    vector<std::pair<string, string>> requested; /* name -> source, conflict check */
    int installed_count = 0;
    vector<string> installed_names;
    string registry_label = "github";   /* registry the package came from
                                         * (TUI panel row; "github" for
                                         * direct github:/https sources) */
};

/* Extract a manifest from a prepared tree (clone or extraction). */
static bool prepare_from_tree(const string& tree, string* err, Manifest* m) {
    *m = load_manifest(tree);
    if (!m->ok) {
        *err = m->error;
        return false;
    }
    if (!file_exists(tree + "/" + m->main)) {
        *err = "manifest main entry '" + m->main + "' does not exist in " + tree;
        return false;
    }
    return true;
}

static bool fetch_to_cache(const PkgSource& src, string* err, string* tree_out,
                           string* commit_out) {
    if (!git_available()) {
        *err = "git is not available on PATH — Git installs need the git CLI";
        pkg_diag("PKG007", *err,
                 "install git (e.g. 'apt install git') or install the package "
                 "from a local directory instead");
        return false;
    }
    if (!url_chars_ok(src.repo_url)) {
        *err = "invalid characters in repository URL";
        return false;
    }

    mkdirs(git_cache_root());
    string cache_dir = git_cache_dir_for(src);

    /* A cache entry is usable only when git can resolve its HEAD AND the
     * entry is a non-bare clone with a checked-out worktree (manifest
     * discovery reads the worktree). A directory can exist yet be unusable
     * (interrupted clone, empty or partially initialized directory, bare
     * clone, deleted worktree, leftover file); such entries used to be
     * trusted blindly, which made install read the manifest from an empty
     * worktree and fail with PKG002. Repair by re-cloning THIS entry only
     * — other cache entries and installed packages are never touched. */
    bool cache_ok = false;
    if (dir_exists(cache_dir) && dir_exists(cache_dir + "/.git")) {
        string head = run_capture({"git", "-C", cache_dir,
                                   "rev-parse", "--verify", "HEAD"});
        if (!head.empty()) {
            DIR* d = opendir(cache_dir.c_str());
            if (d) {
                struct dirent* de;
                int entries = 0;
                while ((de = readdir(d)) != NULL) {
                    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") ||
                        !strcmp(de->d_name, ".git") ||
                        !strcmp(de->d_name, ".cache-url")) continue;
                    entries++;
                }
                closedir(d);
                cache_ok = entries > 0;
            }
        }
    }
    if (!cache_ok) {
        if (dir_exists(cache_dir) || file_exists(cache_dir)) remove_tree(cache_dir);
        string tmp = git_cache_root() + "/.tmp-" + git_cache_key(src) + "-" +
                     std::to_string((long)getpid());
        remove_tree(tmp);
        int rc = 1;
        if (src.ref_kind == "commit") {
            run_capture({"git", "init", "--quiet", tmp}, &rc);
            if (rc == 0) {
                run_capture({"git", "-C", tmp, "remote", "add", "origin", src.repo_url});
                run_capture({"git", "-C", tmp, "fetch", "--depth", "1",
                             "--quiet", "origin", src.ref}, &rc);
                if (rc == 0) {
                    run_capture({"git", "-C", tmp, "checkout", "--quiet", "FETCH_HEAD"});
                    rc = file_exists(tmp + "/.git/HEAD") ? 0 : 1;
                }
            }
        } else if (!src.ref.empty()) {
            /* tag or branch: shallow single-branch clone */
            run_capture({"git", "clone", "--depth", "1", "--quiet",
                         "--branch", src.ref, src.repo_url, tmp}, &rc);
            rc = dir_exists(tmp + "/.git") ? 0 : 1;
        } else {
            run_capture({"git", "clone", "--depth", "1", "--quiet",
                         src.repo_url, tmp}, &rc);
            rc = dir_exists(tmp + "/.git") ? 0 : 1;
        }
        if (rc != 0 || !dir_exists(tmp)) {
            remove_tree(tmp);
            /* distinguish a missing ref from a network/auth failure */
            if (!src.ref.empty()) {
                string kind_flag = src.ref_kind == "commit" ? "" :
                                   (src.ref_kind == "tag" ? "--tags" : "--heads");
                string ls = kind_flag.empty()
                    ? run_capture({"git", "ls-remote", src.repo_url, src.ref})
                    : run_capture({"git", "ls-remote", kind_flag, src.repo_url, src.ref});
                if (ls.empty()) {
                    *err = "ref '" + src.ref + "' not found in " + safe_url(src.repo_url);
                    pkg_diag("PKG005", *err,
                             "list available refs with 'git ls-remote --tags <url>' "
                             "or install without a ref");
                    return false;
                }
            }
            *err = "git clone failed for " + safe_url(src.repo_url) +
                   " (network unreachable, repository private, or git missing)";
            pkg_diag("PKG001", *err,
                     "check the URL and your network; authentication failures are "
                     "reported without credentials");
            return false;
        }
        if (rename(tmp.c_str(), cache_dir.c_str()) != 0) {
            remove_tree(tmp);
            *err = "cannot finalize the Git cache entry";
            return false;
        }
        write_file_atomic(cache_dir + "/.cache-url", safe_url(src.repo_url) + "\n");
    }

    string commit = run_capture({"git", "-C", cache_dir, "rev-parse", "HEAD"});
    *tree_out = cache_dir;
    *commit_out = commit;
    return true;
}

/* Extract a .mz.pkg.zip / .zip package archive (self-contained ZIP
 * reader — store + deflate, CRC-verified, budgeted like npm/lib/zip.js). */
static bool extract_zip_archive(const string& archive, string* err, string* tree_out) {
    mkdirs(git_cache_root());
    string tmp = git_cache_root() + "/.ziparch-" + std::to_string((long)getpid()) + "-" +
                 std::to_string((long)time(NULL));
    char eb[512];
    eb[0] = '\0';
    if (mz_zip_extract(archive.c_str(), tmp.c_str(), eb, sizeof(eb)) != 0) {
        remove_tree(tmp);
        *err = eb[0] ? eb : ("zip extraction failed for " + archive);
        return false;
    }
    /* if the archive has a single top-level dir, use it as the tree */
    DIR* d = opendir(tmp.c_str());
    string inner;
    if (d) {
        struct dirent* e;
        int dirs = 0, files = 0;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            if (dir_exists(tmp + "/" + e->d_name)) { dirs++; inner = e->d_name; }
            else files++;
        }
        closedir(d);
        if (dirs == 1 && files == 0) {
            *tree_out = tmp + "/" + inner;
            return true;
        }
    }
    *tree_out = tmp;
    return true;
}

static bool extract_archive(const string& archive, string* err, string* tree_out) {
    bool is_tgz = archive.size() > 7 &&
                  (archive.compare(archive.size() - 7, 7, ".tar.gz") == 0 ||
                   archive.compare(archive.size() - 4, 4, ".tgz") == 0);
    bool is_zip = archive.size() > 4 && archive.compare(archive.size() - 4, 4, ".zip") == 0;
    if (!is_tgz && !is_zip) {
        *err = "unsupported archive format (use a directory, a .tar.gz or a .zip package)";
        return false;
    }
    if (is_zip) return extract_zip_archive(archive, err, tree_out);
    mkdirs(git_cache_root());
    string tmp = git_cache_root() + "/.arch-" + std::to_string((long)getpid()) + "-" +
                 std::to_string((long)time(NULL));
    mkdirs(tmp);
    pid_t pid = fork();
    if (pid == 0) {
        devnull_all_child();
        /* GNU tar refuses absolute paths and '..' members by default */
        vector<char*> argv;
        argv.push_back(const_cast<char*>("tar"));
        argv.push_back(const_cast<char*>("-xzf"));
        argv.push_back(const_cast<char*>(archive.c_str()));
        argv.push_back(const_cast<char*>("-C"));
        argv.push_back(const_cast<char*>(tmp.c_str()));
        argv.push_back(NULL);
        execvp("tar", argv.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        remove_tree(tmp);
        *err = "archive extraction failed for " + archive;
        return false;
    }
    /* if the archive has a single top-level dir, use it as the tree */
    DIR* d = opendir(tmp.c_str());
    string inner;
    if (d) {
        struct dirent* e;
        int dirs = 0, files = 0;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            if (dir_exists(tmp + "/" + e->d_name)) { dirs++; inner = e->d_name; }
            else files++;
        }
        closedir(d);
        if (dirs == 1 && files == 0) {
            *tree_out = tmp + "/" + inner;
            return true;
        }
    }
    *tree_out = tmp;
    return true;
}

/* ------------------------------------------------------------------ */
/* binary release installation (MZX library containers)                */
/* ------------------------------------------------------------------ */

static const unsigned long long MZX_ARTIFACT_CAP = 64ull * 1024 * 1024;

/* Sensible metadata freshness (spec: "cache manifests and release
 * metadata with sensible expiration"): mozhi.toml manifests and
 * latest-release lookups younger than this are served from the local
 * cache without a network round trip; `mz update` bypasses the release
 * JSON cache so version bumps are seen immediately. */
static const long PKG_META_TTL = 15 * 60; /* seconds */

/* curl a URL to a file via mz_fetch (execvp, no shell). Returns false
 * with err set. When ui_label is non-NULL and the interactive UI is
 * allowed (see mz_ttyui.h), the download renders a live progress bar
 * (speed + ETA, 3.17.0) on stderr instead of running silently.
 * total_hint skips the HEAD probe when the size is already known from
 * release asset metadata. */
static bool curl_to_file(const string& url, const string& dest, string* err,
                         const char* ui_label = NULL,
                         unsigned long long total_hint = 0) {
    MzFetchOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.max_time_sec = 120;
    opts.max_bytes = MZX_ARTIFACT_CAP;
    MzFetchResult res;
    int ok = mz_fetch_file(url.c_str(), dest.c_str(), &opts, ui_label,
                           total_hint, &res);
    if (!ok) {
        *err = "download failed or empty: " + url;
        if (res.http_code)
            *err += " (HTTP " + std::to_string(res.http_code) + ")";
        else if (res.net_err[0])
            *err += string(" (") + res.net_err + ")";
        else
            *err += " (network error, missing release asset, or offline)";
    }
    return ok;
}

/* SHA-256 of a file (vendored rfc6234 implementation, streamed). */
static bool file_sha256_hex(const string& path, string* hex) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    SHA256Context ctx;
    SHA256Reset(&ctx);
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        SHA256Input(&ctx, buf, (unsigned int)n);
    }
    uint8_t digest[SHA256HashSize];
    int rc = SHA256Result(&ctx, digest);
    fclose(f);
    if (rc != shaSuccess) return false;
    static const char* hx = "0123456789abcdef";
    hex->clear();
    for (int i = 0; i < SHA256HashSize; i++) {
        *hex += hx[digest[i] >> 4];
        *hex += hx[digest[i] & 15];
    }
    return true;
}

/* Copy a single regular file (no symlinks, no shell). Used by the
 * artifact content cache. Returns false with err set on failure. */
static bool copy_file_plain(const string& src, const string& dst, string* err) {
    struct stat st;
    if (lstat(src.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        if (err) *err = "missing or irregular file: " + src;
        return false;
    }
    FILE* in = fopen(src.c_str(), "rb");
    if (!in) { if (err) *err = "cannot read " + src; return false; }
    FILE* of = fopen(dst.c_str(), "wb");
    if (!of) { fclose(in); if (err) *err = "cannot write " + dst; return false; }
    char buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, of) != n) { ok = false; break; }
    }
    fclose(in);
    fclose(of);
    if (!ok && err) *err = "copy failed: " + src;
    return ok;
}

/* Extract "user/repo" from an https github URL. */
static bool github_slug(const PkgSource& src, string* slug) {
    const string& u = src.repo_url;
    const string prefix = "https://github.com/";
    if (u.rfind(prefix, 0) != 0) return false;
    string rest = u.substr(prefix.size());
    if (rest.rfind(".git") == rest.size() - 4 && rest.size() > 4) {
        rest = rest.substr(0, rest.size() - 4);
    }
    size_t slash = rest.find('/');
    if (slash == string::npos || slash == 0 || slash + 1 >= rest.size() ||
        rest.find('/', slash + 1) != string::npos) return false;
    *slug = rest;
    return true;
}

/* Fetch the mozhi.toml manifest for user/repo at ref (HEAD when empty).
 * TTL-cached (3.17.0): the raw manifest for a slug@ref is reused for
 * PKG_META_TTL seconds, so repeated installs/resolutions do one request
 * instead of N. Offline fallback keeps installs working without network. */
static bool fetch_remote_manifest(const string& slug, const string& ref,
                                  string* text_out, string* err) {
    string url = string(mz_fetch_github_raw()) + "/" + slug + "/" +
                 (ref.empty() ? string("HEAD") : ref) + "/mozhi.toml";
    string key = "manifest/" + slug + "@" + (ref.empty() ? "HEAD" : ref);
    char* body = NULL;
    int from_cache = 0;
    MzFetchResult res;
    if (!mz_fetch_cached(url.c_str(), key.c_str(), PKG_META_TTL,
                         MZX_ARTIFACT_CAP, NULL, &body, &from_cache, &res)) {
        *err = "manifest fetch failed for " + slug +
               (res.http_code ? " (HTTP " + std::to_string(res.http_code) + ")"
                              : (res.net_err[0] ? string(" (") + res.net_err + ")"
                                                : string(" (network error, offline)")));
        return false;
    }
    string text = body ? body : "";
    free(body);
    if (text.empty() || text.find("[package]") == string::npos) {
        *err = "manifest fetch returned no readable mozhi.toml";
        return false;
    }
    *text_out = text;
    return true;
}

/* Parse the first whitespace token of a .sha256 sidecar ("abc123... name"). */
static string sidecar_checksum(const string& content) {
    string v = trim(strip_comment(content));
    size_t sp = v.find_first_of(" \t");
    if (sp != string::npos) v = v.substr(0, sp);
    for (char& c : v) c = (char)tolower((unsigned char)c);
    return v;
}

/* Pick the release artifact for THIS machine: the [release.platforms]
 * entry matching mzx_platform_id() wins, then the default [release]
 * artifact / [mzx] entry (single-artifact releases, backward compatible
 * with 3.15.0). Returns "" when nothing applies. */
static string pick_release_artifact(const Manifest& m) {
    const char* self = mzx_platform_id();
    for (auto& p : m.release_platforms) {
        if (p.first == self) return p.second;
    }
    return m.release_artifact.empty() ? m.mzx_entry : m.release_artifact;
}

/* true when [release.platforms] has an entry for this machine. */
static bool platforms_has_native(const Manifest& m) {
    const char* self = mzx_platform_id();
    for (auto& p : m.release_platforms) {
        if (p.first == self) return true;
    }
    return false;
}

/* "linux-x86_64 (artifact.mzx), linux-aarch64 (...)" — for error help
 * text that shows the maintainer which platforms ARE published. */
static string declared_platform_list(const Manifest& m) {
    string out;
    for (size_t i = 0; i < m.release_platforms.size(); i++) {
        if (i) out += ", ";
        out += m.release_platforms[i].first +
               " (" + m.release_platforms[i].second + ")";
    }
    return out;
}

/* Extract asset name -> size pairs from a GitHub release JSON body
 * (minimal scanner: "assets": [ { "name": "x", ..., "size": N, ... } ]).
 * Used for the progress-bar size hint so downloads do not need a HEAD
 * probe — the request already paid for itself. */
static void parse_release_assets(const string& body,
                                 vector<std::pair<string, unsigned long long>>* out) {
    if (!out) return;
    size_t assets = body.find("\"assets\"");
    if (assets == string::npos) return;
    size_t end = body.find("]", assets);
    if (end == string::npos) end = body.size();
    size_t pos = assets;
    string name;
    while (pos < end) {
        size_t npos = body.find("\"name\"", pos);
        if (npos == string::npos || npos > end) break;
        size_t q1 = body.find('"', npos + 6);
        if (q1 == string::npos) break;
        size_t q2 = body.find('"', q1 + 1);
        if (q2 == string::npos) break;
        name = body.substr(q1 + 1, q2 - q1 - 1);
        pos = q2 + 1;
        /* the "size" field that follows THIS name (before the next one) */
        size_t nnext = body.find("\"name\"", pos);
        if (nnext == string::npos || nnext > end) nnext = end;
        size_t spos = body.find("\"size\"", pos);
        if (spos != string::npos && spos < nnext) {
            size_t colon = body.find(':', spos);
            if (colon != string::npos) {
                unsigned long long v = strtoull(body.c_str() + colon + 1, NULL, 10);
                if (v > 0 && !name.empty())
                    out->push_back({name, v});
            }
        }
        pos = nnext;
    }
}

/* Resolve the release tag for a binary install: explicit tag, or the
 * repo's latest GitHub release. When asset_sizes is non-NULL it receives
 * the release's asset name -> size mapping (used to skip the HEAD probe
 * for the progress bar — zero extra HTTP requests). */
static bool resolve_release_tag(const string& slug, const string& ref,
                                const string& ref_kind, string* tag, string* err,
                                vector<std::pair<string, unsigned long long>>* asset_sizes = NULL,
                                bool refresh = false) {
    if (ref_kind == "tag" && !ref.empty()) {
        /* explicit tag: the /releases/latest lookup is unnecessary — the
         * download URL and checksum sidecar are fully determined. Any
         * size hint comes from the HEAD probe (interactive only). */
        *tag = ref;
        return true;
    }
    string api = string(mz_fetch_github_api()) + "/repos/" + slug + "/releases/latest";
    char* body = NULL;
    int from_cache = 0;
    MzFetchResult res;
    int ok;
    if (refresh) {
        /* `mz update` wants the CURRENT latest release, not the cached
         * one (within the TTL a new release would be invisible) */
        ok = mz_fetch_text(api.c_str(), MZX_ARTIFACT_CAP,
                           "application/vnd.github+json", &body, &res);
    } else {
        ok = mz_fetch_cached(api.c_str(), ("release/" + slug).c_str(), PKG_META_TTL,
                             MZX_ARTIFACT_CAP, "application/vnd.github+json",
                             &body, &from_cache, &res);
    }
    if (!ok) {
        *err = "cannot resolve the latest release for " + slug + " (" +
               (res.http_code ? "HTTP " + std::to_string(res.http_code)
                              : string(res.net_err[0] ? res.net_err : "network error")) +
               ") — pin a version: mz install github:" + slug + "@v1.0.0";
        return false;
    }
    string body_str = body ? body : "";
    free(body);
    if (asset_sizes) parse_release_assets(body_str, asset_sizes);
    size_t pos = body_str.find("\"tag_name\"");
    if (pos == string::npos) {
        *err = "latest release lookup returned no tag_name for " + slug +
               " — pin a version: mz install github:" + slug + "@v1.0.0";
        return false;
    }
    size_t q1 = body_str.find('"', pos + 10);
    size_t q2 = q1 == string::npos ? string::npos : body_str.find('"', q1 + 1);
    if (q2 == string::npos || q2 == q1 + 1) {
        *err = "latest release lookup returned an invalid tag_name for " + slug;
        return false;
    }
    *tag = body_str.substr(q1 + 1, q2 - q1 - 1);
    for (char c : *tag) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ||
              c == '+')) {
            *err = "release tag contains invalid characters";
            return false;
        }
    }
    return true;
}

/* Download the artifact + sidecar from the GitHub release and verify the
 * checksum. Returns the temp artifact path via *out.
 *
 * 3.17.0 fast path:
 *   - content cache: $MOZHI_HOME/cache/artifacts/<slug>@<tag>-<artifact>
 *     keeps verified artifacts; a warm reinstall/update of the SAME
 *     artifact downloads nothing (checksum re-verified from the cached
 *     sidecar, then the file re-hashed — security checks are never
 *     skipped for speed).
 *   - cold path: artifact + sidecar download IN PARALLEL (independent
 *     read-only transfers, see mz_fetch_pair).
 *   - known asset sizes skip the interactive HEAD probe. */
static bool download_release_artifact(const string& slug, const string& tag,
                                      const string& artifact,
                                      string* out_path, string* sha_hex,
                                      string* err,
                                      const vector<std::pair<string, unsigned long long>>* asset_sizes = NULL) {
    string cache = mozhi_home() + "/cache";
    mkdirs(cache);
    string art = cache + "/artifact-" + std::to_string((long)getpid()) + ".mzx";
    string sum = art + ".sha256";
    unlink(art.c_str());
    unlink(sum.c_str());

    string url = string(mz_fetch_github_download()) + "/" + slug +
                 "/releases/download/" + tag + "/" + artifact;

    /* persistent artifact cache (keyed by slug@tag+artifact, content-
     * verified below). MZ_PKG_NO_CACHE=1 = benchmark mode: every install
     * downloads like the 3.16.x installer did. */
    bool artifact_cache_ok = true;
    {
        const char* noc = getenv("MZ_PKG_NO_CACHE");
        if (noc && noc[0] && strcmp(noc, "0") != 0) artifact_cache_ok = false;
    }
    string safe_slug;
    for (char c : slug) safe_slug.push_back(
        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ? c : '~');
    string store_dir = cache + "/artifacts";
    mkdirs(store_dir);
    string store_art = store_dir + "/" + safe_slug + "@" + tag + "-" + artifact;
    string store_sum = store_art + ".sha256";

    string expected;
    bool have_sidecar = false;
    if (artifact_cache_ok && file_exists(store_art) && file_exists(store_sum)) {
        string cached_sum = sidecar_checksum(read_file(store_sum));
        if (cached_sum.size() == 64) {
            string cached_hash;
            if (file_sha256_hex(store_art, &cached_hash) && cached_hash == cached_sum) {
                /* warm cache hit: copy, re-verify, done — no HTTP at all */
                if (copy_file_plain(store_art, art, err)) {
                    mz_ttyui_step("down", "artifact served from the local cache (%s)",
                                  artifact.c_str());
                    expected = cached_sum;
                    have_sidecar = true;
                }
            } else {
                /* stale/corrupt cache entry — refresh it */
                unlink(store_art.c_str());
                unlink(store_sum.c_str());
            }
        }
    }

    if (!have_sidecar) {
        unsigned long long size_hint = 0;
        if (asset_sizes) {
            for (auto& p : *asset_sizes)
                if (p.first == artifact) { size_hint = p.second; break; }
        }
        /* cold: artifact + sidecar in parallel (safe: independent URLs,
         * distinct temp destinations); interactive mode draws one bar */
        MzFetchResult ra, rb;
        bool both = mz_fetch_pair(url.c_str(), art.c_str(),
                                  (url + ".sha256").c_str(), sum.c_str(),
                                  NULL, artifact.c_str(), size_hint,
                                  (artifact + ".sha256").c_str(),
                                  &ra, &rb) == 1;
        if (!both || !file_exists(art) || !file_exists(sum)) {
            /* fall back to the sequential path for precise diagnostics */
            if (!file_exists(art)) {
                if (!curl_to_file(url, art, err, artifact.c_str(), size_hint)) {
                    *err = "release artifact '" + artifact + "' not available for tag " +
                           tag + " (" + *err + ")";
                    return false;
                }
            }
            if (!file_exists(sum) &&
                !curl_to_file(url + ".sha256", sum, err,
                              (artifact + ".sha256").c_str())) {
                *err = "checksum sidecar '" + artifact + ".sha256' not published for " +
                       tag + " — refusing to install an unverified binary";
                unlink(art.c_str());
                return false;
            }
        }
    }

    struct stat st;
    if (stat(art.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
        (unsigned long long)st.st_size > MZX_ARTIFACT_CAP ||
        (unsigned long long)st.st_size == 0) {
        *err = "downloaded artifact is missing, empty or exceeds the 64 MiB cap";
        unlink(art.c_str());
        return false;
    }
    string expected_final = expected;
    if (expected_final.empty()) expected_final = sidecar_checksum(read_file(sum));
    unlink(sum.c_str());
    if (expected_final.size() != 64) {
        *err = "checksum sidecar for " + artifact + " is not a SHA-256 hex string";
        unlink(art.c_str());
        return false;
    }
    /* checksum verification (animated resolution on a TTY via task lines) */
    mz_ttyui_task_begin("SHA-256 verifying %s", artifact.c_str());
    string actual;
    bool hash_ok = file_sha256_hex(art, &actual);
    if (hash_ok && expected_final == actual) {
        mz_ttyui_task_end(1);
    } else {
        mz_ttyui_task_end(0);
        if (!hash_ok) {
            *err = "cannot hash the downloaded artifact";
        } else {
            *err = "SHA-256 mismatch for " + artifact + " (expected " +
                   expected_final + ", got " + actual +
                   ") — the download is corrupted or was tampered with (PKG016)";
            /* poisoned cache entries are never kept */
            unlink(store_art.c_str());
            unlink(store_sum.c_str());
        }
        unlink(art.c_str());
        return false;
    }

    /* verified: populate the persistent cache for the next install */
    {
        FILE* sf = fopen(store_sum.c_str(), "w");
        if (sf) { fprintf(sf, "%s  %s\n", expected_final.c_str(), artifact.c_str()); fclose(sf); }
        if (!copy_file_plain(art, store_art, NULL)) unlink(store_sum.c_str());
    }
    *out_path = art;
    *sha_hex = actual;
    return true;
}

/* Install exactly: mozhi.toml + <artifact>.mzx + metadata.json.
 * No source files, no scripts, nothing executed. Atomic (staging +
 * rename). Returns the same contract as install_binary_release. */
static int install_binary_from_manifest(const PkgSource& src,
                                        const Manifest& m,
                                        const string& artifact_path,
                                        const string& artifact_name,
                                        const string& sha_hex,
                                        const string& tag,
                                        const string& description,
                                        InstallCtx* ctx, string* err,
                                        int* out_installed = NULL) {
    if (!m.dependencies.empty()) {
        *err = "binary-only release '" + m.name +
               "' declares [dependencies] — binary modules cannot have "
               "package dependencies in this runtime version";
        pkg_diag("PKG004", *err, NULL);
        return -1;
    }

    /* container integrity + identity validation (no execution) */
    MzxContainer c;
    char cerr[640] = {0};
    if (mzx_container_read(artifact_path.c_str(), &c, cerr, sizeof(cerr)) != 0) {
        *err = string("downloaded artifact failed container verification: ") + cerr;
        pkg_diag("PKG012", *err, NULL);
        return -1;
    }
    string ident_err;
    if (strcmp(c.name, m.name.c_str()) != 0 ||
        strcmp(c.version, m.version.c_str()) != 0) {
        ident_err = "container identity mismatch: manifest says " + m.name +
                    " " + m.version + " but the artifact metadata says " +
                    c.name + " " + c.version + " (PKG002)";
        mzx_container_free(&c);
        pkg_diag("PKG002", ident_err,
                 "the release artifact does not match its manifest — do not "
                 "install mismatched releases");
        *err = ident_err;
        return -1;
    }
    if (strcmp(c.platform, mzx_platform_id()) != 0) {
        ident_err = string("container was built for platform '") + c.platform +
                    "' but this machine is '" + mzx_platform_id() + "' (PKG013)";
        string help;
        if (m.release_platforms.empty()) {
            help = "install a release built for your platform — maintainers "
                   "publish per-platform artifacts and list them in the "
                   "[release.platforms] section of mozhi.toml (3.15.1+)";
        } else {
            help = "this release declares: " + declared_platform_list(m) +
                   " — none matches this machine. Maintainers add a '" +
                   string(mzx_platform_id()) + "' entry to [release.platforms] "
                   "and publish the matching .mzx (+ .sha256) on the release";
        }
        mzx_container_free(&c);
        pkg_diag("PKG013", ident_err, help.c_str());
        *err = ident_err;
        return -1;
    }
    mz_ttyui_step("ok", "container verified (%s, ABI %u, identity %s %s)",
                  c.platform, c.abi_version, c.name, c.version);
    mzx_container_free(&c);

    /* already installed? */
    string root_dir = ctx->root.empty() ? packages_root() : ctx->root;
    string pkg_dir = root_dir + "/" + m.name;
    vector<InstalledEntry> installed = load_records(ctx->global_scope);
    bool already = false;
    for (auto& e : installed) if (e.name == m.name) already = true;
    if (already && dir_exists(pkg_dir) && !ctx->force && !ctx->update_mode) {
        string reason = "package '" + m.name + "' is already installed (" +
                        m.version + ")";
        string help = "use 'mz update " + m.name + "' to refresh it, or "
                      "'mz install " + src.raw + " --force' to reinstall";
        pkg_diag("PKG008", reason, help.c_str());
        *err = reason;
        return -1;
    }

    /* canonical installed manifest (values are charset-validated upstream) */
    string manifest_text;
    manifest_text += "# installed by `mz install` (binary-only release; "
                     "source code excluded)\n";
    manifest_text += "[package]\n";
    manifest_text += "name = \"" + m.name + "\"\n";
    manifest_text += "version = \"" + m.version + "\"\n";
    manifest_text += "entry = \"" + artifact_name + "\"\n";
    manifest_text += "type = \"library\"\n\n";
    manifest_text += "[release]\n";
    manifest_text += "enabled = true\n";
    manifest_text += "format = \"mzx\"\n";
    manifest_text += "artifact = \"" + artifact_name + "\"\n";
    manifest_text += "install = \"binary-only\"\n";
    manifest_text += "exclude_source = true\n\n";
    manifest_text += "[mzx]\n";
    manifest_text += "module = \"" + m.mzx_module + "\"\n";
    manifest_text += "abi = \"1\"\n";
    if (!m.mzx_exports.empty()) {
        manifest_text += "\n[mzx.exports]\n";
        for (auto& ex : m.mzx_exports) {
            manifest_text += ex.first + " = " +
                (ex.second < 0 ? string("\"variadic\"") : std::to_string(ex.second)) + "\n";
        }
    }

    /* metadata.json */
    string meta;
    meta += "{\n";
    meta += "  \"name\": \"" + json_escape(m.name) + "\",\n";
    meta += "  \"version\": \"" + json_escape(m.version) + "\",\n";
    meta += "  \"module\": \"" + json_escape(m.mzx_module) + "\",\n";
    meta += "  \"description\": \"" + json_escape(description) + "\",\n";
    meta += "  \"source\": \"" + json_escape(src.display) + "\",\n";
    meta += "  \"tag\": \"" + json_escape(tag) + "\",\n";
    meta += "  \"artifact\": \"" + json_escape(artifact_name) + "\",\n";
    meta += "  \"artifact_sha256\": \"" + sha_hex + "\",\n";
    meta += "  \"platform\": \"" + json_escape(mzx_platform_id()) + "\",\n";
    meta += "  \"abi\": 1,\n";
    meta += "  \"installed_at\": \"" + now_iso() + "\"\n";
    meta += "}\n";

    /* atomic install: stage the three files, then rename */
    mkdirs(root_dir);
    string staging = root_dir + "/.staging-" + m.name + "-" +
                     std::to_string((long)getpid());
    remove_tree(staging);
    mkdirs(staging);
    string cerr2;
    if (!write_file_atomic(staging + "/mozhi.toml", manifest_text)) {
        remove_tree(staging);
        *err = "cannot write installed manifest";
        pkg_diag("PKG001", *err, NULL);
        return -1;
    }
    /* copy the verified artifact into the staging dir (no symlinks) */
    {
        string copied = staging + "/" + artifact_name;
        FILE* in = fopen(artifact_path.c_str(), "rb");
        if (!in) { remove_tree(staging); *err = "artifact vanished"; return -1; }
        FILE* out = fopen(copied.c_str(), "wb");
        if (!out) { fclose(in); remove_tree(staging);
            *err = "cannot write artifact into the install root"; return -1; }
        char buf[65536];
        size_t n;
        bool ok = true;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
            if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
        }
        fclose(in);
        fclose(out);
        if (!ok) { remove_tree(staging); *err = "artifact copy failed"; return -1; }
        chmod(copied.c_str(), 0600);
    }
    if (!write_file_atomic(staging + "/metadata.json", meta)) {
        remove_tree(staging);
        *err = "cannot write metadata.json";
        pkg_diag("PKG001", *err, NULL);
        return -1;
    }

    string backup = root_dir + "/.backup-" + m.name + "-" +
                    std::to_string((long)getpid());
    if (dir_exists(pkg_dir)) {
        if (rename(pkg_dir.c_str(), backup.c_str()) != 0) {
            remove_tree(staging);
            *err = "cannot replace the installed package directory";
            return -1;
        }
    }
    if (rename(staging.c_str(), pkg_dir.c_str()) != 0) {
        remove_tree(staging);
        if (dir_exists(backup)) rename(backup.c_str(), pkg_dir.c_str());
        *err = "cannot finalize the binary package install";
        pkg_diag("PKG001", *err, NULL);
        return -1;
    }
    remove_tree(backup);

    /* records (same registry as source installs) */
    InstalledEntry e;
    e.name = m.name;
    e.version = m.version;
    e.source = src.display;
    e.repo = src.repo_url;
    e.ref = tag;
    e.installed_at = now_iso();
    vector<InstalledEntry> updated;
    for (auto& old : load_records(ctx->global_scope)) {
        if (old.name != m.name) updated.push_back(old);
    }
    updated.push_back(e);
    save_records(updated, ctx->global_scope);

    ctx->installed_count++;
    ctx->installed_names.push_back(m.name);
    if (out_installed) (*out_installed)++;
    mz_ttyui_step("pkg", "installed %s %s — binary-only MZX module (%s)",
                  m.name.c_str(), m.version.c_str(), mzx_platform_id());
    printf("installed %s %s (binary-only, MZX library module, %s)\n",
           m.name.c_str(), m.version.c_str(), artifact_name.c_str());
    return 1;
}

/* Detect a binary release for this source and install it if required.
 * Returns 1 = binary-only install completed, 0 = no binary release
 * config (caller continues with the source path), -1 = hard failure.
 * Never executes package code and never falls back to a source install
 * when the manifest demands binary-only. */
static int install_binary_release(const PkgSource& src, InstallCtx* ctx,
                                  string* err, int* out_installed) {
    Manifest m;
    string artifact;        /* downloaded/staged artifact path */
    string sha_hex;
    string tag;

    if (src.is_local && dir_exists(src.local_path)) {
        string text = read_file(src.local_path + "/mozhi.toml");
        if (text.empty()) text = read_file(src.local_path + "/package.toml");
        if (text.empty()) return 0; /* no manifest — source path reports it */
        m = parse_manifest_text(text, src.local_path + "/mozhi.toml");
        if (!m.ok) return 0; /* invalid manifest — source path reports PKG002 */
        if (!m.release_enabled || m.release_format != "mzx") return 0;
        if (m.release_install == "source") return 0;
        /* local binary-only: the artifact for THIS platform must already
         * be in the tree ([release.platforms] entry wins, then the default) */
        string a = pick_release_artifact(m);
        if (!a.empty() && !m.release_platforms.empty() &&
            !platforms_has_native(m)) {
            mz_ttyui_note("no [release.platforms] entry for %s — trying the "
                          "default artifact '%s'", mzx_platform_id(), a.c_str());
        }
        if (a.empty()) {
            a = m.name + ".mzx";
            if (!m.release_platforms.empty()) {
                *err = "release lists no artifact for platform '" +
                       string(mzx_platform_id()) + "' — [release.platforms] "
                       "declares: " + declared_platform_list(m) + " (PKG013)";
                pkg_diag("PKG013", *err,
                         ("maintainers: publish a '" + string(mzx_platform_id()) +
                          "' .mzx (+ .sha256) on the release and add it to "
                          "[release.platforms] in mozhi.toml").c_str());
                return -1;
            }
        }
        if (!valid_artifact_name(a)) {
            *err = "manifest release artifact '" + a + "' is not a valid "
                   "artifact filename";
            pkg_diag("PKG002", *err, NULL);
            return -1;
        }
        string cand = src.local_path + "/" + a;
        if (!file_exists(cand)) {
            cand = src.local_path + "/build/" + a;
            if (!file_exists(cand)) {
                if (m.release_install == "both") return 0;
                *err = "binary-only manifest but no artifact at " + a +
                       " (run 'mz pkg build --format mzx' first)";
                pkg_diag("PKG012", *err, NULL);
                return -1;
            }
        }
        if (m.release_install == "both") {
            /* prefer binary; fall back to source on failure */
            string lerr;
            string empty_sha, empty_tag = src.ref;
            int rc = install_binary_from_manifest(src, m, cand, a, empty_sha,
                                                  empty_tag, m.description,
                                                  ctx, &lerr);
            if (rc == 1) { if (out_installed) (*out_installed)++; return 1; }
            fprintf(stderr,
                    "warning: binary artifact rejected (%s) — falling back "
                    "to the source install ([release] install = \"both\")\n",
                    lerr.c_str());
            return 0;
        }
        /* checksum of a local artifact is computed (informational) */
        string local_sha;
        file_sha256_hex(cand, &local_sha);
        mz_ttyui_step("ok", "checksum computed (sha256 %.16s...)",
                      local_sha.c_str());
        mz_ttyui_step("info", "installing from local tree (%s)",
                      m.release_platforms.empty() || platforms_has_native(m)
                          ? mzx_platform_id() : "default artifact");
        int rc = install_binary_from_manifest(src, m, cand, a, local_sha,
                                              src.ref, m.description, ctx, err);
        if (rc == 1 && out_installed) (*out_installed)++;
        return rc;
    }

    if (src.is_local) return 0; /* archives: source path */

    /* remote git source: manifest-first, no clone when binary-only */
    string slug;
    if (!github_slug(src, &slug)) return 0;
    string text;
    string merr;
    if (!fetch_remote_manifest(slug, src.ref, &text, &merr)) {
        return 0; /* unreachable/offline/404: source path handles it */
    }
    m = parse_manifest_text(text, slug + "/mozhi.toml@" +
                            (src.ref.empty() ? "HEAD" : src.ref));
    if (!m.ok) return 0; /* invalid manifest — the git path reports PKG002 */
    if (!m.release_enabled || m.release_format != "mzx") return 0;
    if (m.release_install == "source") return 0;

    string platform_note;
    if (m.release_platforms.empty()) {
        platform_note = "single artifact";
    } else if (platforms_has_native(m)) {
        platform_note = string("platform ") + mzx_platform_id();
    } else {
        platform_note = declared_platform_list(m);
    }
    mz_ttyui_step("pkg", "%s %s — MZX binary release (%s)", m.name.c_str(),
                  m.version.c_str(), platform_note.c_str());

    mz_ttyui_panel_begin("Mozhi Package Manager");
    mz_ttyui_panel_row("Registry", "%s", ctx->registry_label.c_str());
    mz_ttyui_panel_row("Package", "%s", m.name.c_str());
    mz_ttyui_panel_row("Version", "%s", m.version.c_str());
    mz_ttyui_panel_row("Platform", "%s", mzx_platform_id());
    mz_ttyui_panel_row("Source", "%s", slug.c_str());
    mz_ttyui_panel_end();

    /* native-platform artifact selection: the [release.platforms] entry
     * matching this machine wins; the plain [release] artifact is the
     * fallback for single-artifact (3.15.0-style) releases. */
    string a = pick_release_artifact(m);
    if (a.empty()) a = m.name + ".mzx";
    if (!platforms_has_native(m) && !m.release_platforms.empty()) {
        if (a == m.name + ".mzx") {
            /* no entry for this machine and no default artifact either:
             * downloading anything would fail the platform check — fail
             * closed now with the list of published platforms (PKG013) */
            *err = "release lists no artifact for platform '" +
                   string(mzx_platform_id()) + "' — [release.platforms] "
                   "declares: " + declared_platform_list(m) + " (PKG013)";
            if (m.release_install == "both") return 0;
            pkg_diag("PKG013", *err,
                     ("maintainers: publish a '" + string(mzx_platform_id()) +
                      "' .mzx (+ .sha256) on the release and add it to "
                      "[release.platforms] in mozhi.toml").c_str());
            return -1;
        }
        mz_ttyui_note("no [release.platforms] entry for %s — trying the "
                      "default artifact '%s'", mzx_platform_id(), a.c_str());
    }
    if (!valid_artifact_name(a)) {
        *err = "manifest release artifact '" + a + "' is not a valid "
               "artifact filename";
        pkg_diag("PKG002", *err, NULL);
        return -1;
    }
    vector<std::pair<string, unsigned long long>> asset_sizes;
    if (!resolve_release_tag(slug, src.ref, src.ref_kind, &tag, err, &asset_sizes,
                             ctx->update_mode)) {
        if (m.release_install == "both") return 0;
        pkg_diag("PKG005", *err, NULL);
        return -1;
    }
    mz_ttyui_panel_row("Tag", "%s", tag.c_str());
    if (!download_release_artifact(slug, tag, a, &artifact, &sha_hex, err,
                                   &asset_sizes)) {
        if (m.release_install == "both") {
            fprintf(stderr,
                    "warning: binary release unavailable (%s) — falling back "
                    "to the source install ([release] install = \"both\")\n",
                    err->c_str());
            return 0;
        }
        pkg_diag("PKG012", *err, NULL);
        return -1;
    }
    mz_ttyui_step("ok", "checksum verified (sha256 %.16s...) via %s.sha256",
                  sha_hex.c_str(), a.c_str());
    int rc = install_binary_from_manifest(src, m, artifact, a, sha_hex, tag,
                                          m.description, ctx, err);
    unlink(artifact.c_str());
    if (rc == 1 && out_installed) (*out_installed)++;
    if (rc == 1)
        mz_ttyui_banner(1, "Installation completed successfully.");
    return rc;
}

/* Shared tail of every tree-based install: manifest parse, conflict and
 * cycle detection, dependency recursion, atomic staging + rename and the
 * pkg.json/installed.toml record. Called by install_one (git/dir/archive
 * sources) and by the registry-manager release-tag path below. */
static bool install_one(const string& raw_source, InstallCtx* ctx, string* err,
                        int* out_installed = NULL);

static bool install_from_tree(const PkgSource& src, const string& tree, const string& commit,
                              InstallCtx* ctx, string* err, int* out_installed) {
    Manifest m;
    if (!prepare_from_tree(tree, err, &m)) {
        pkg_diag("PKG002", *err,
                 "every package needs a [package] section with name, version "
                 "and entry (main accepted) in mozhi.toml");
        return false;
    }

    /* conflict detection: same name requested from different sources */
    string identity = source_identity(src);
    for (auto& r : ctx->requested) {
        if (r.first == m.name && r.second != identity) {
            string reason = "package '" + m.name + "' is required from two sources: '" +
                            r.second + "' and '" + src.raw + "'";
            pkg_diag("PKG015", reason,
                     "align the [dependencies] entries so the package comes from "
                     "one source and version");
            *err = reason;
            return false;
        }
    }
    ctx->requested.push_back({m.name, identity});

    /* cycle detection */
    for (auto& c : ctx->chain) {
        if (c == m.name) {
            string chain_str;
            for (auto& s : ctx->chain) chain_str += s + " -> ";
            chain_str += m.name;
            string reason = "circular dependency detected: " + chain_str;
            pkg_diag("PKG006", reason,
                     "restructure the packages so dependencies form a DAG");
            *err = reason;
            return false;
        }
    }

    string root_dir = ctx->root.empty() ? packages_root() : ctx->root;
    string pkg_dir = root_dir + "/" + m.name;
    vector<InstalledEntry> installed = load_records(ctx->global_scope);
    bool already = false;
    for (auto& e : installed) if (e.name == m.name) already = true;
    if (already && dir_exists(pkg_dir) && !ctx->force && !ctx->update_mode) {
        string reason = "package '" + m.name + "' is already installed (" +
                        m.version + ")";
        string help = "use 'mz update " + m.name + "' to refresh it, or 'mz install " +
                      src.raw + " --force' to reinstall";
        pkg_diag("PKG008", reason, help.c_str());
        *err = reason;
        return false;
    }

    /* validate deps BEFORE writing anything (fail-closed, atomic install) */
    ctx->chain.push_back(m.name);
    ctx->depth++;
    vector<std::pair<string, string>> dep_specs = m.dependencies;
    for (auto& dep : dep_specs) {
        int dep_installed = 0;
        if (!install_one(dep.second, ctx, err, &dep_installed)) {
            ctx->depth--;
            ctx->chain.pop_back();
            return false;
        }
        if (out_installed && dep_installed) *out_installed += dep_installed;
    }
    ctx->depth--;
    ctx->chain.pop_back();

    /* atomic install: stage + rename, previous version kept until rename */
    mkdirs(root_dir);
    string staging = root_dir + "/.staging-" + m.name + "-" +
                     std::to_string((long)getpid());
    remove_tree(staging);
    int files = 0;
    string copy_err;
    if (!copy_tree(tree, staging, &copy_err, &files)) {
        remove_tree(staging);
        *err = "package copy failed: " + copy_err;
        pkg_diag("PKG016", *err,
                 "the package tree must contain only regular files (no symlinks "
                 "or special files), each under 8 MiB");
        return false;
    }

    string backup = root_dir + "/.backup-" + m.name + "-" +
                    std::to_string((long)getpid());
    if (dir_exists(pkg_dir)) {
        if (rename(pkg_dir.c_str(), backup.c_str()) != 0) {
            remove_tree(staging);
            *err = "cannot replace the installed package directory";
            return false;
        }
    }
    if (rename(staging.c_str(), pkg_dir.c_str()) != 0) {
        remove_tree(staging);
        if (dir_exists(backup)) rename(backup.c_str(), pkg_dir.c_str());
        *err = "cannot finalize the package install";
        pkg_diag("PKG001", *err, NULL);
        return false;
    }
    remove_tree(backup);

    /* record — re-read installed.toml FRESH because dependency installs
     * above have already appended their own entries */
    InstalledEntry e;
    e.name = m.name;
    e.version = m.version;
    e.source = src.display;
    e.repo = src.is_local ? "" : src.repo_url;
    e.ref = src.ref;
    e.commit = commit;
    e.installed_at = now_iso();
    vector<InstalledEntry> updated;
    for (auto& old : load_records(ctx->global_scope)) {
        if (old.name != m.name) updated.push_back(old);
    }
    updated.push_back(e);
    save_records(updated, ctx->global_scope);

    ctx->installed_count++;
    ctx->installed_names.push_back(m.name);
    if (out_installed) (*out_installed)++;
    return true;
}

/* Registry-relative single-file entry: fetch from the registry's own
 * location (raw/API with token, local read, plain URL fetch), write
 * ~/.mozhi/libs/<alias>.mz and record it in the libs ledger. Mirrors the
 * npm launcher's installFromRegistrySource. */
static bool install_registry_relative(const MzRgEntry* e, InstallCtx* ctx, string* err,
                                      int* out_installed) {
    char tmp[1024];
    char reb[512];
    if (mz_rg_fetch_relative(e, tmp, sizeof(tmp), reb, sizeof(reb)) != 0) {
        *err = reb;
        return false;
    }
    string text = read_file(tmp, 8 * 1024 * 1024);
    unlink(tmp);
    if (text.empty()) {
        pkg_diag("PKG001", "registry-relative package staging failed", NULL);
        *err = "staged file unreadable";
        return false;
    }
    string alias = e->import_as[0] ? e->import_as : e->name;
    string label;
    if (strcmp(e->registry_kind, "github") == 0) {
        label = string(e->repo) + "@" + (e->branch[0] ? e->branch : "main") +
                (e->subpath[0] ? "/" + string(e->subpath) : "") + "/" + e->source;
    } else {
        label = e->source[0] ? e->source : "registry-relative";
    }
    char dest[1024];
    if (mz_rg_install_lib(text.data(), text.size(), alias.c_str(),
                          e->version[0] ? e->version : "", e->registry, label.c_str(),
                          dest, sizeof(dest)) != 0) {
        pkg_diag("PKG001", "cannot write the single-file lib into ~/.mozhi/libs", NULL);
        *err = "libs install failed";
        return false;
    }
    printf("installed: %s%s\n", e->name,
           e->version[0] ? (string(" v") + e->version).c_str() : "");
    printf("  location: %s\n", dest);
    printf("  registry: %s (single-file lib)\n", e->registry);
    ctx->installed_count++;
    ctx->installed_names.push_back(e->name);
    if (out_installed) (*out_installed)++;
    return true;
}

static bool install_one(const string& raw_source, InstallCtx* ctx, string* err,
                        int* out_installed) {
    if (ctx->depth > 16) {
        pkg_diag("PKG004", "dependency chain exceeds 16 levels",
                 "flatten the dependency graph or install the leaf packages directly");
        *err = "dependency chain too deep";
        return false;
    }

    PkgSource src;
    string perr;
    if (!parse_source(raw_source, &src, &perr)) {
        /* Bare package name: resolve through the default registry index and
         * every registry added with `mz i rg add` (3.16.4 native port of
         * the npm launcher's multi-registry manager). */
        if (mz_rg_name_like(raw_source.c_str())) {
            MzRgEntry e;
            int rr = mz_rg_resolve_bare(raw_source.c_str(), &e);
            if (rr == MZ_RG_OK) {
                /* the TUI panel shows WHICH registry served the package */
                ctx->registry_label = e.registry[0] ? e.registry : "default";
                if (strcmp(e.kind, "relative") == 0) {
                    bool ok = install_registry_relative(&e, ctx, err, out_installed);
                    ctx->registry_label = "github";
                    return ok;
                }
                /* Release-tag entry: download <name>.mz.pkg.zip from the
                 * release (verified against checksums-sha256.txt when the
                 * release carries one), unzip, run the standard install. */
                char zpath[1024];
                char sha[128];
                char reb[512];
                if (mz_rg_fetch_release(&e, raw_source.c_str(), zpath, sizeof(zpath), sha,
                                        sizeof(sha), reb, sizeof(reb)) != 0) {
                    *err = reb;
                    return false;
                }
                string ztree;
                if (!extract_zip_archive(zpath, err, &ztree)) {
                    unlink(zpath);
                    return false;
                }
                unlink(zpath);
                PkgSource rsrc;
                rsrc.raw = raw_source;
                rsrc.repo_url = "https://github.com/" + string(e.repo) + ".git";
                rsrc.ref = e.tag;
                rsrc.ref_kind = "tag";
                rsrc.display = string(e.repo) +
                               (e.tag[0] ? "@" + string(e.tag) : " (latest)");
                bool ok = install_from_tree(rsrc, ztree, "", ctx, err, out_installed);
                remove_tree(ztree);
                return ok;
            }
            if (rr == MZ_RG_ERROR) {
                *err = "registry resolution failed";
                return false;
            }
            /* MZ_RG_NOT_FOUND: fall through to the classic PKG001 */
        }
        pkg_diag("PKG001", perr,
                 "valid forms: github:<user>/<repo>[@tag|#ref], @user/repo, "
                 "https://…git, ./local-dir, ./archive.tar.gz\n"
                 "  or a registry package name: mz i rg add <user>/<repo>, then mz install <pkg>");
        *err = perr;
        return false;
    }

    /* Binary release path: when the manifest enables an MZX binary-only
     * release, install exactly the manifest + artifact + metadata and
     * never the source tree. Checked before any clone/download of source. */
    {
        string berr;
        int brc = install_binary_release(src, ctx, &berr, out_installed);
        if (brc == 1) return true;
        if (brc == -1) { *err = berr; return false; }
    }

    string tree, commit;
    if (src.is_local) {
        if (dir_exists(src.local_path)) {
            tree = src.local_path;
            /* Track the source revision for local git trees too: installed
             * metadata must record WHICH commit was installed, not just
             * where it came from (Phase A requirement — commit pinning). */
            if (git_available() && dir_exists(src.local_path + "/.git")) {
                string head = run_capture({"git", "-C", src.local_path,
                                           "rev-parse", "--verify", "HEAD"});
                if (!head.empty()) commit = head;
            }
        } else if (file_exists(src.local_path)) {
            if (!extract_archive(src.local_path, err, &tree)) {
                pkg_diag("PKG002", "package archive could not be extracted: " + *err,
                         "supported archives: .tar.gz, .tgz and .zip package "
                         "archives (a .zip must pass CRC and entry-name checks)");
                return false;
            }
        } else {
            *err = "local package path does not exist: " + src.local_path;
            pkg_diag("PKG003", *err, "check the path and run from the right directory");
            return false;
        }
    } else {
        if (!fetch_to_cache(src, err, &tree, &commit)) return false;
    }
    return install_from_tree(src, tree, commit, ctx, err, out_installed);
}

/* ------------------------------------------------------------------ */
/* CLI commands                                                        */
/* ------------------------------------------------------------------ */

int cmd_install(int argc, char** argv) {
    vector<string> sources;
    bool force = false;
    bool global_scope = false;
    string root;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--force" || a == "-f") force = true;
        else if (a == "-g" || a == "--global") global_scope = true;
        else if (a == "--root" && i + 1 < argc) root = argv[++i];
        else if (a == "--help" || a == "-h") {
            printf("usage: mz install <source>... [-g] [--force] [--root DIR]\n"
                   "       (short alias: mz i <source>...)\n\n"
                   "scopes:\n"
                   "  (default)                  install into <cwd>/.pkg/ and register ./pkg.json\n"
                   "  -g | --global              install into ~/.mozhi/packages and register\n"
                   "                             ~/.mozhi/pkg.json ($MOZHI_PACKAGES overrides)\n"
                   "  --root DIR                 install into DIR (registered in ./pkg.json)\n\n"
                   "sources:\n"
                   "  github:<user>/<repo>          GitHub repository (default branch)\n"
                   "  github:<user>/<repo>@v1.0.0   pinned release tag\n"
                   "  @user/repo                    shorthand for github:<user>/<repo>\n"
                   "  github:<user>/<repo>#main     branch\n"
                   "  github:<user>/<repo>#<sha>    commit\n"
                   "  https://host/user/repo.git    any HTTPS Git URL\n"
                   "  ./my-package                  local directory\n"
                   "  ./my-package.tar.gz           local archive\n\n"
                   "Binary releases: a manifest with [release] enabled = true and\n"
                   "install = \"binary-only\" installs only the verified MZX\n"
                   "library container (.mzx) from the GitHub Release — no source\n"
                   "code, no compiler toolchain needed on this machine.\n\n"
                   "Multi-platform: list per-platform artifacts in\n"
                   "[release.platforms] (mozhi.toml) and 'mz install' picks\n"
                   "the one built for this machine automatically:\n\n"
                   "  [release.platforms]\n"
                   "  linux-x86_64 = \"mz-http-linux-x86_64.mzx\"\n"
                   "  linux-aarch64 = \"mz-http-linux-aarch64.mzx\"\n\n"
                   "Every install auto-writes a pkg.json registry (package, version,\n"
                   "source, commit) that 'mz pkg info' and 'mz pkg list' read.\n");
            return 0;
        }
        else if (!a.empty() && a[0] == '-') {
            pkg_diag("CLI003", "unknown install option '" + a + "'",
                     "run 'mz install --help' for the supported options");
            return 1;
        }
        else sources.push_back(a);
    }
    if (sources.empty()) {
        pkg_diag("CLI003", "'mz install' needs a package source argument",
                 "example: mz install github:crossberry-in/mz-math\n"
                 "  or:    mz i -g github:crossberry-in/mz-math   (global ~/.mozhi)\n"
                 "  run 'mz install --help' for all source forms");
        return 1;
    }

    InstallCtx ctx;
    ctx.force = force;
    if (!root.empty()) {
        ctx.root = root;
        setenv("MOZHI_PACKAGES", root.c_str(), 1); /* imports resolve here too */
    } else if (global_scope) {
        ctx.root = packages_root();
    } else {
        ctx.root = local_packages_root();
    }
    ctx.global_scope = root.empty() ? global_scope : false;
    bool all_ok = true;
    for (auto& s : sources) {
        string err;
        int count = 0;
        if (!install_one(s, &ctx, &err, &count)) {
            all_ok = false;
            break; /* fail-closed: stop at the first failure */
        }
    }
    if (!all_ok) return 1;

    /* project lock file: record the resolved pins of THIS install run
     * when run inside a project (deterministic rebuilds) */
    if (file_exists("mozhi.toml") && !ctx.installed_names.empty()) {
        string lock;
        lock += "# mozhi.lock — resolved package pins, generated by 'mz install'.\n";
        lock += "# Deterministic: same entries, same tree. Do not edit by hand.\n";
        vector<InstalledEntry> all = load_records(ctx.global_scope);
        for (auto& n : ctx.installed_names) {
            for (auto& e : all) {
                if (e.name != n) continue;
                lock += "[[package]]\n";
                lock += "name = \"" + e.name + "\"\n";
                lock += "version = \"" + e.version + "\"\n";
                lock += "source = \"" + e.source + "\"\n";
                if (!e.commit.empty()) lock += "commit = \"" + e.commit + "\"\n";
                lock += "\n";
            }
        }
        write_file_atomic("mozhi.lock", lock);
    }

    for (auto& n : ctx.installed_names) printf("installed %s\n", n.c_str());
    printf("%d package(s) installed into %s (%s scope)\n", ctx.installed_count,
           ctx.root.c_str(), ctx.global_scope ? "global" : "local");
    printf("registry: %s\n", pkg_registry_file(ctx.global_scope).c_str());
    return 0;
}

int cmd_uninstall(int argc, char** argv) {
    vector<string> names;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--help" || a == "-h") {
            printf("usage: mz uninstall <name>...\n\n"
                   "Removes the package from whichever scope owns it: the local\n"
                   "./.pkg/ first, then the global ~/.mozhi/packages root.\n");
            return 0;
        }
        names.push_back(a);
    }
    if (names.empty()) {
        pkg_diag("CLI003", "'mz uninstall' needs a package name",
                 "run 'mz list' to see installed packages");
        return 1;
    }
    for (auto& name : names) {
        if (!valid_pkg_name(name)) {
            pkg_diag("PKG002", "'" + name + "' is not a valid package name", NULL);
            return 1;
        }
        /* ledger-recorded single-file lib (registry-relative install)? */
        if (mz_rg_uninstall_lib(name.c_str(), 1)) {
            printf("uninstalled %s (~/.mozhi/libs)\n", name.c_str());
            continue;
        }
        /* conventional single-file lib locations (npm uninstall parity) */
        {
            string glib = mozhi_home() + "/libs/" + name;
            bool removed = false;
            if (file_exists(glib + ".mz")) {
                unlink((glib + ".mz").c_str());
                removed = true;
            } else if (dir_exists(glib)) {
                remove_tree(glib);
                removed = true;
            }
            if (removed) {
                printf("uninstalled %s (~/.mozhi/libs)\n", name.c_str());
                continue;
            }
        }
        /* find the scope that owns the package: local .pkg first */
        bool global_scope = false;
        bool found = false;
        vector<InstalledEntry> installed = load_records(false);
        for (auto& e : installed) if (e.name == name) { found = true; break; }
        if (!found && dir_exists(string(local_packages_root()) + "/" + name)) found = true;
        if (!found) {
            installed = load_records(true);
            for (auto& e : installed) if (e.name == name) { found = true; global_scope = true; break; }
        }
        if (!found && dir_exists(packages_root() + "/" + name)) {
            found = true;
            global_scope = true;
        }
        if (!found) {
            pkg_diag("PKG003", "package '" + name + "' is not installed",
                     "run 'mz list' to see installed packages");
            return 1;
        }
        string root = global_scope ? packages_root() : string(local_packages_root());
        /* --root DIR installs register as local-scope records but live in
         * DIR (or $MOZHI_PACKAGES), not ./.pkg — fall through to the
         * packages root when the local dir does not hold the package. */
        if (!global_scope && !dir_exists(root + "/" + name) &&
            dir_exists(packages_root() + "/" + name)) {
            root = packages_root();
            global_scope = true;
        }
        /* protect packages that others depend on (both scopes) */
        string dependents;
        vector<InstalledEntry> others = load_records(false);
        vector<InstalledEntry> gothers = load_records(true);
        for (int pass = 0; pass < 2; pass++) {
            bool gs = pass == 1;
            const vector<InstalledEntry>& list = gs ? gothers : others;
            for (auto& e : list) {
                if (e.name == name) continue;
                string dir = (gs ? packages_root() : string(local_packages_root())) + "/" + e.name;
                Manifest m = load_manifest(dir);
                if (!m.ok) continue;
                for (auto& dep : m.dependencies) {
                    if (dep.first == name) dependents += (dependents.empty() ? "" : ", ") + e.name;
                }
            }
        }
        if (!dependents.empty()) {
            pkg_diag("PKG015", "package '" + name + "' is still required by: " + dependents,
                     "uninstall the dependent packages first, or remove the "
                     "[dependencies] entries from their manifests");
            return 1;
        }
        string pkg_dir = root + "/" + name;
        if (!dir_exists(pkg_dir)) {
            pkg_diag("PKG003", "package '" + name + "' is not installed",
                     "run 'mz list' to see installed packages");
            return 1;
        }
        if (!remove_tree(pkg_dir)) {
            pkg_diag("PKG001", "cannot remove " + pkg_dir, NULL);
            return 1;
        }
        /* fresh re-read: earlier names in the same run may have rewritten
         * the registry already */
        vector<InstalledEntry> fresh = load_records(global_scope);
        vector<InstalledEntry> updated;
        for (auto& e : fresh) if (e.name != name) updated.push_back(e);
        save_records(updated, global_scope);
        printf("uninstalled %s (%s)\n", name.c_str(),
               global_scope ? "global" : "local .pkg");
    }
    return 0;
}

int cmd_pkg_update(int argc, char** argv) {
    bool all = false;
    vector<string> names;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--all") all = true;
        else if (a == "--help" || a == "-h") { printf("usage: mz update <name>|--all\n"); return 0; }
        else names.push_back(a);
    }
    vector<InstalledEntry> local = load_records(false);
    vector<InstalledEntry> global = load_records(true);
    if (local.empty() && global.empty()) {
        printf("no packages installed\n");
        return 0;
    }
    /* target = (record, scope that owns it) */
    vector<std::pair<InstalledEntry, bool>> targets;
    vector<string> lib_updates;   /* ledger libs resolved by name (3.17.0) */
    if (all) {
        for (auto& e : local) targets.push_back({e, false});
        for (auto& e : global) targets.push_back({e, true});
    } else {
        if (names.empty()) {
            pkg_diag("CLI003", "'mz update' needs a package name or --all",
                     "example: mz update math   |   mz update --all");
            return 1;
        }
        for (auto& n : names) {
            bool found = false;
            for (auto& e : local) {
                if (e.name == n) { targets.push_back({e, false}); found = true; }
            }
            for (auto& e : global) {
                if (e.name == n) { targets.push_back({e, true}); found = true; }
            }
            if (!found) {
                /* ledger-recorded single-file lib (registry-relative
                 * install)? update = re-resolve + reinstall (3.17.0) */
                if (valid_pkg_name(n) && mz_rg_name_like(n.c_str())) {
                    MzRgEntry e;
                    if (mz_rg_resolve_bare(n.c_str(), &e) == MZ_RG_OK) {
                        lib_updates.push_back(n);
                        found = true;
                    }
                }
                if (!found) {
                    pkg_diag("PKG003", "package '" + n + "' is not installed", NULL);
                    return 1;
                }
            }
        }
    }
    int rc = 0;
    for (auto& n : lib_updates) {
        InstallCtx lctx;
        lctx.force = true;
        lctx.global_scope = true;
        lctx.root = packages_root();
        string lerr;
        int count = 0;
        if (!install_one(n, &lctx, &lerr, &count)) {
            fprintf(stderr, "update %s failed: %s\n", n.c_str(), lerr.c_str());
            rc = 1;
        } else {
            printf("updated %s (~/.mozhi/libs)\n", n.c_str());
        }
    }
    for (auto& t : targets) {
        const InstalledEntry& e = t.first;
        bool gs = t.second;
        if (e.source.empty()) { rc = 1; continue; }
        InstallCtx ctx;
        ctx.force = true;
        ctx.update_mode = true;
        ctx.global_scope = gs;
        ctx.root = gs ? packages_root() : string(local_packages_root());
        string err;
        /* invalidate ONLY this source's cache entry so update really
         * refreshes; other packages' cache entries stay intact (the cache
         * is a shallow clone per url+ref, so a targeted removal forces a
         * fresh clone of exactly this source) */
        if (!e.repo.empty()) {
            PkgSource s;
            string sperr;
            if (parse_source(e.source, &s, &sperr) && !s.is_local) {
                remove_tree(git_cache_dir_for(s));
            }
        }
        int count = 0;
        if (!install_one(e.source, &ctx, &err, &count)) {
            fprintf(stderr, "update %s failed: %s\n", e.name.c_str(), err.c_str());
            rc = 1;
        } else {
            printf("updated %s (%s)\n", e.name.c_str(), gs ? "global" : "local .pkg");
        }
    }
    return rc;
}

int cmd_pkg_list(int argc, char** argv) {
    bool available = false;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--available") available = true;
        else if (a == "--help" || a == "-h") { printf("usage: mz list [--available]\n"); return 0; }
    }
    if (!available) {
        vector<InstalledEntry> local = load_records(false);
        vector<InstalledEntry> global = load_records(true);
        char lbuf[8192];
        int libs = mz_rg_ledger_lines(1, lbuf, sizeof(lbuf));
        if (local.empty() && global.empty() && libs == 0) {
            printf("no packages installed\n");
            printf("try: mz install github:crossberry-in/mz-math\n");
            return 0;
        }
        if (!local.empty()) {
            printf("local packages (%s):\n", local_packages_root().c_str());
            printf("%-20s %-10s %s\n", "NAME", "VERSION", "SOURCE");
            for (auto& e : local) {
                printf("%-20s %-10s %s\n", e.name.c_str(), e.version.c_str(), e.source.c_str());
            }
        }
        if (!global.empty()) {
            if (!local.empty()) printf("\n");
            printf("global packages (%s):\n", packages_root().c_str());
            printf("%-20s %-10s %s\n", "NAME", "VERSION", "SOURCE");
            for (auto& e : global) {
                printf("%-20s %-10s %s\n", e.name.c_str(), e.version.c_str(), e.source.c_str());
            }
        }
        if (libs > 0) {
            if (!local.empty() || !global.empty()) printf("\n");
            printf("registry libs (~/.mozhi/libs):\n");
            printf("%-20s %-10s %s\n", "NAME", "VERSION", "REGISTRY");
            printf("%s", lbuf);
        }
        return 0;
    }
    /* --available: the official registry index (cached, refreshed online) */
    string reg = read_file(registry_file());
    if (reg.empty()) {
        mkdirs(mozhi_home() + "/registry");
        pid_t pid = fork();
        if (pid == 0) {
            devnull_all_child();
            vector<char*> argv;
            argv.push_back(const_cast<char*>("curl"));
            argv.push_back(const_cast<char*>("-fsSL"));
            argv.push_back(const_cast<char*>("--max-time"));
            argv.push_back(const_cast<char*>("10"));
            argv.push_back(const_cast<char*>(
                "https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/mozhi-registry.json"));
            argv.push_back(const_cast<char*>("-o"));
            argv.push_back(const_cast<char*>(registry_file().c_str()));
            argv.push_back(NULL);
            execvp("curl", argv.data());
            _exit(127);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        reg = read_file(registry_file());
    }
    if (reg.empty()) {
        printf("registry unavailable (offline) — 'mz list --available' needs the "
               "official registry index\n");
        return 1;
    }
    printf("available packages (official registry):\n");
    /* minimal JSON scan: "name": "..." pairs */
    size_t pos = 0;
    int count = 0;
    while ((pos = reg.find("\"name\"", pos)) != string::npos) {
        size_t q1 = reg.find('"', pos + 6);
        if (q1 == string::npos) break;
        size_t q2 = reg.find('"', q1 + 1);
        if (q2 == string::npos) break;
        printf("  %s\n", reg.substr(q1 + 1, q2 - q1 - 1).c_str());
        pos = q2 + 1;
        count++;
        if (count > 200) break;
    }
    if (count == 0) printf("  (registry has no entries)\n");
    return 0;
}

int cmd_pkg_search(int argc, char** argv) {
    /* Publisher-scoped filters (backwards compatible: a bare query keeps
     * the exact 3.20.0 behavior — installed hits first, then unfiltered
     * MZLib results).
     *   --all               explicitly search every publisher
     *   --official          only the official publisher's packages
     *   --publisher <id>    only one publisher's packages               */
    string q;
    string pub_filter;
    bool official_only = false;
    bool all_mode = false;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--all") all_mode = true;
        else if (a == "--official") official_only = true;
        else if (a == "--publisher" && i + 1 < argc) pub_filter = argv[++i];
        else if (a.rfind("--publisher=", 0) == 0) pub_filter = a.substr(12);
        else if (a == "--help" || a == "-h") {
            printf("usage: mz search <query> [--all|--official|--publisher <id>]\n\n"
                   "  mz search datetime            installed + all registry publishers\n"
                   "  mz search datetime --official only the official publisher\n"
                   "  mz search datetime --publisher developer-x\n");
            return 0;
        }
        else if (a[0] == '-') {
            pkg_diag("CLI003", "unknown search option '" + a + "'",
                     "flags: --all, --official, --publisher <id>");
            return 1;
        }
        else if (q.empty()) q = a;
        else q += " " + a;
    }
    if (q.empty()) {
        pkg_diag("CLI003", "'mz search' needs a query",
                 "example: mz search math");
        return 1;
    }
    if (!pub_filter.empty() && official_only) {
        pkg_diag("CLI003", "--official and --publisher cannot be combined",
                 "pick one scope per search");
        return 1;
    }
    /* search installed packages first (offline, always works) */
    vector<InstalledEntry> scopes[2] = { load_records(false), load_records(true) };
    const char* scope_names[2] = { "local", "global" };
    int hits = 0;
    for (int s = 0; s < 2; s++) {
        for (auto& e : scopes[s]) {
            if (e.name.find(q) != string::npos) {
                printf("%-8s %-16s %-10s %s\n", scope_names[s], e.name.c_str(),
                       e.version.c_str(), e.source.c_str());
                hits++;
            }
        }
    }
    printf("%d installed package(s) matching '%s'\n", hits, q.c_str());
    /* MZLib registry search (tera: the public registry client). Local
     * hits stay first; an unreachable registry is a note, not an error.
     * Every registry row carries its publisher identity — results from
     * different publishers are never mixed without labels, and the
     * official publisher's rows always sort first. */
    {
        MzMzlibPackage results[20];
        int nres = 0;
        char rerr[256] = {0};
        if (mz_mzlib_search(q.c_str(), results, 20, &nres, rerr, sizeof(rerr)) == 1) {
            string official = mz_regcfg_publisher();
            /* official-first, stable within each group */
            MzMzlibPackage* begin = results;
            MzMzlibPackage* end = results + nres;
            std::stable_sort(begin, end,
                             [&official](const MzMzlibPackage& a,
                                         const MzMzlibPackage& b) {
                                 bool ao = official == a.owner;
                                 bool bo = official == b.owner;
                                 if (ao != bo) return ao;   /* official first */
                                 return false;
                             });
            int shown = 0;
            string scope_note = all_mode ? " (all publishers)"
                                : official_only ? " (official only)"
                                : (!pub_filter.empty() ? " (publisher " + pub_filter + ")"
                                                       : "");
            for (int i = 0; i < nres; i++) {
                MzMzlibPackage& p = results[i];
                if (official_only && official != p.owner) continue;
                if (!pub_filter.empty() && pub_filter != p.owner) continue;
                if (!shown)
                    printf("\n%s registry (%s):\n", mz_regcfg_name(),
                           mz_mzlib_base());
                string ident = string(p.owner) + "/" + p.name;
                if (!p.owner[0]) ident = p.name;   /* anonymous sample rows */
                printf("%-24s %-8s %-9s %s\n", ident.c_str(), p.version,
                       p.verified ? "verified" : "unverified", p.install);
                shown++;
            }
            if (shown)
                printf("%d registry package(s) matching '%s'%s\n", shown,
                       q.c_str(), scope_note.c_str());
            else
                printf("no registry package(s) matching '%s'%s\n", q.c_str(),
                       scope_note.c_str());
            if (shown)
                printf("install with: mz pkg add <publisher>/<name>\n");
        } else {
            printf("registry search unavailable (%s) — 'mz list --available' "
                   "uses the offline-cached index\n", rerr);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* export listing (lexer + parser based — real symbol analysis)         */
/* ------------------------------------------------------------------ */

static bool list_exports(const string& dir, vector<string>* pub_fns,
                         vector<string>* all_fns, string* err,
                         int* out_file_count = NULL) {
    if (out_file_count) *out_file_count = 0;
    Manifest m = load_manifest(dir);
    if (!m.ok) { *err = m.error; return false; }
    /* entry file + every .mz under src/ */
    vector<string> files;
    files.push_back(dir + "/" + m.main);
    string srcdir = dir + "/src";
    DIR* d = opendir(srcdir.c_str());
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            size_t len = strlen(e->d_name);
            if (len > 3 && strcmp(e->d_name + len - 3, ".mz") == 0) {
                string full = srcdir + "/" + e->d_name;
                if (full != files[0]) files.push_back(full);
            }
        }
        closedir(d);
    }
    if (out_file_count) *out_file_count = (int)files.size();
    for (auto& f : files) {
        string src = read_file(f);
        if (src.empty()) continue;
        MZDiagnostics dg;
        diag_setup_global(&dg);
        Lexer* lex = lexer_new(src.c_str());
        Parser* parser = parser_new(lex);
        parser_set_diagnostics(parser, &dg);
        Program* prog = parser_parse_program(parser);
        if (mz_diag_error_count(&dg) > 0) {
            mz_diag_finalize(&dg);
            mz_errors_assign_ids(&dg);
            mz_diag_render(&dg, stderr);
            mz_diag_free(&dg);
            parser_free(parser);
            lexer_free(lex);
            *err = "parse error in " + f;
            return false;
        }
        mz_diag_free(&dg);
        for (ASTNode* s = prog->statements; s; s = s->next) {
            if (s->type != NODE_FUNC) continue;
            FuncDeclaration* fd = (FuncDeclaration*)s;
            if (!fd->name) continue;
            all_fns->push_back(fd->name);
            if (fd->is_public) pub_fns->push_back(fd->name);
        }
        parser_free(parser);
        lexer_free(lex);
    }
    return true;
}

static int pkg_info_for_dir(const string& dir, bool global_scope);

int cmd_pkg_info(int argc, char** argv) {
    if (argc < 1) {
        /* no name: print the pkg.json registries (local, then global) —
         * the version record 'mz install' maintains automatically */
        vector<InstalledEntry> local = load_records(false);
        vector<InstalledEntry> global = load_records(true);
        if (local.empty() && global.empty()) {
            printf("no packages registered yet — 'mz install <source>' creates pkg.json\n");
            printf("example: mz install github:crossberry-in/mz-math\n");
            return 0;
        }
        printf("%-20s %-10s %-8s %s\n", "NAME", "VERSION", "SCOPE", "SOURCE");
        for (auto& e : local) {
            printf("%-20s %-10s %-8s %s\n", e.name.c_str(), e.version.c_str(),
                   "local", e.source.c_str());
        }
        for (auto& e : global) {
            printf("%-20s %-10s %-8s %s\n", e.name.c_str(), e.version.c_str(),
                   "global", e.source.c_str());
        }
        return 0;
    }
    string name = argv[0];
    if (!valid_pkg_name(name)) {
        pkg_diag("PKG002", "'" + name + "' is not a valid package name", NULL);
        return 1;
    }
    /* local .pkg installs win over the global root */
    string dir = string(local_packages_root()) + "/" + name;
    if (dir_exists(dir)) return pkg_info_for_dir(dir, false);
    dir = packages_root() + "/" + name;
    if (dir_exists(dir)) return pkg_info_for_dir(dir, true);
    pkg_diag("PKG003", "package '" + name + "' is not installed",
             "run 'mz list' to see installed packages, or install it first; "
             "'mz pkg inspect ./dir' inspects a package directory");
    return 1;
}

/* Print package details for a resolved directory (installed package or
 * a package directory on disk; used by 'mz info' and 'mz pkg inspect').
 * Registry fields (version pin, source, commit, install time) come from
 * the scope's pkg.json. */
static int pkg_info_for_dir(const string& dir, bool global_scope) {
    Manifest m = load_manifest(dir);
    if (!m.ok) {
        pkg_diag("PKG002", m.error, "reinstall the package to repair the manifest");
        return 1;
    }
    /* match an installed record by manifest name for source/commit info;
     * registry vector must outlive rec */
    vector<InstalledEntry> registry_snapshot = load_records(global_scope);
    const InstalledEntry* rec = NULL;
    for (auto& e : registry_snapshot) if (e.name == m.name) rec = &e;
    printf("name:          %s\n", m.name.c_str());
    printf("version:       %s\n", m.version.c_str());
    if (!m.description.empty()) printf("description:   %s\n", m.description.c_str());
    printf("type:          %s\n", m.type.empty() ? "library" : m.type.c_str());
    printf("entry:         %s\n", m.main.c_str());
    printf("location:      %s\n", dir.c_str());
    printf("scope:         %s\n", global_scope ? "global" : "local");
    if (rec) {
        printf("source:        %s\n", rec->source.c_str());
        if (!rec->commit.empty()) printf("commit:        %s\n", rec->commit.c_str());
        printf("installed at:  %s\n", rec->installed_at.c_str());
    }
    if (!m.dependencies.empty()) {
        printf("dependencies:\n");
        for (auto& d : m.dependencies) printf("  %s = %s\n", d.first.c_str(), d.second.c_str());
    }
    vector<string> pub_fns, all_fns;
    string err;
    if (list_exports(dir, &pub_fns, &all_fns, &err)) {
        if (!pub_fns.empty()) {
            printf("exports (pub):\n");
            for (auto& f : pub_fns) printf("  fn %s\n", f.c_str());
        } else if (!all_fns.empty()) {
            printf("functions (no pub declared — all visible to importers):\n");
            for (auto& f : all_fns) printf("  fn %s\n", f.c_str());
        }
    }
    return 0;
}

/* resolve a package argument to a directory: path, installed name, or cwd.
 * Reports the owning scope when the caller wants it. */
static string resolve_pkg_dir_arg(const string& arg, string* err,
                                  bool* global_scope = NULL) {
    if (dir_exists(arg)) return arg;
    if (arg == "." && file_exists("./mozhi.toml")) return ".";
    string dir = string(local_packages_root()) + "/" + arg;
    if (dir_exists(dir)) {
        if (global_scope) *global_scope = false;
        return dir;
    }
    dir = packages_root() + "/" + arg;
    if (dir_exists(dir)) {
        if (global_scope) *global_scope = true;
        return dir;
    }
    *err = "package '" + arg + "' is neither a directory nor installed";
    return "";
}

static int pkg_sub_create(int argc, char** argv) {
    bool layout_external = false;
    bool use_mzpkg = false;
    bool offline = false;
    string name;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--layout" && i + 1 < argc && string(argv[i + 1]) == "external") {
            layout_external = true; i++;
        }
        else if (a == "--mzpkg") use_mzpkg = true;
        else if (a == "--offline") offline = true;
        else if (name.empty() && a[0] != '-') name = a;
        else {
            pkg_diag("CLI003", "unexpected argument '" + a + "'",
                     "usage: mz pkg create <name> [--layout external] [--mzpkg] [--offline]");
            return 1;
        }
    }
    if (name.empty()) {
        pkg_diag("CLI003", "'mz pkg create' needs a package name",
                 "example: mz pkg create mypackage [--layout external]");
        return 1;
    }
    if (!valid_pkg_name(name)) {
        pkg_diag("PKG002", "'" + name + "' is not a valid package name "
                 "(letters, digits, '-' and '_', must not start with a digit)", NULL);
        return 1;
    }
    if (dir_exists(name)) {
        pkg_diag("PKG001", "directory '" + name + "' already exists",
                 "choose another name or remove the directory");
        return 1;
    }
    mkdirs(name + "/src");
    mkdirs(name + "/tests");
    Manifest m;
    m.name = name;
    m.version = "0.1.0";
    m.main = "src/main.mz";
    m.type = "library";
    string toml;
    toml += "[package]\n";
    toml += "name = \"" + name + "\"\n";
    toml += "version = \"0.1.0\"\n";
    toml += "description = \"A Mozhi package\"\n";
    toml += "main = \"src/main.mz\"\n";
    toml += "type = \"library\"\n";
    if (use_mzpkg) {
        /* tera canonical form: pin the Mozhi family the package is
         * developed and tested against + declare the target metadata */
        toml += "mozhi = \"" MOZHI_VERSION "\"\n";
        toml += "\n[source]\nlanguage = \"mz\"\n";
        toml += "\n[registry]\npublish = true\n";
    }
    toml += "\n[dependencies]\n";
    string manifest_file = use_mzpkg ? "mzpkg.toml" : "mozhi.toml";
    if (!write_file_atomic(name + "/" + manifest_file, toml)) {
        pkg_diag("PKG001", "cannot write " + manifest_file, NULL);
        return 1;
    }
    string main_mz =
        "# " + name + " — public functions are importable by consumers.\n"
        "pub fn hello() {\n    return \"hello from " + name + "\"\n}\n\n"
        "pub fn add(a, b) {\n    return a + b\n}\n\n"
        "fn private_helper() {\n    return 42\n}\n";
    write_file_atomic(name + "/src/main.mz", main_mz);
    write_file_atomic(name + "/tests/" + name + ".test.mz",
        string("# run with: mozhi test   |   mz pkg verify --full\n") +
        "import tool from \"../src/main.mz\"\n" +
        "assert_eq(tool.add(1, 2), 3, \"add works\")\n" +
        "assert_eq(tool.hello() != \"\", true, \"hello works\")\n");
    write_file_atomic(name + "/.gitignore", string("build/\n"));

    if (layout_external) {
        /* tera external-package layout (master prompt §5): only the
         * directories that carry meaning for this package shape. native/
         * and adapters/abi/ are intentionally NOT created for a pure
         * .mz package — create them when a native implementation exists. */
        mkdirs(name + "/examples");
        mkdirs(name + "/build");
        write_file_atomic(name + "/README.md",
            "# " + name + "\n\n"
            "A Mozhi package in the tera external-package layout.\n\n"
            "- " + manifest_file + " — package manifest (mzpkg.toml is the "
            "canonical tera form; mozhi.toml remains accepted)\n"
            "- src/ — pure .mz sources\n"
            "- tests/ — unit tests (`mz test tests`); integration scripts "
            "in tests/integration/ run during `mz pkg verify --full`\n"
            "- examples/ — runnable examples\n"
            "- build/ — generated artifacts (never committed)\n\n"
            "Verify: `mz pkg verify --full --require-registry " + name + "`\n"
            "Publish: `mz pkg publish " + name + " --repo <owner>/" + name + "`\n");
        write_file_atomic(name + "/examples/demo.mz",
            "# runs with: mz run examples/demo.mz\n"
            "import tool from \"../src/main.mz\"\n\n"
            "print(tool.hello())\n"
            "print(tool.add(20, 22))\n");
        write_file_atomic(name + "/CHANGELOG.md",
            "# Changelog\n\n## 0.1.0\n\n- Initial scaffold.\n");
        mkdirs(name + "/.github/workflows");
        write_file_atomic(name + "/.github/workflows/verify.yml",
            string(
            "# Runs the tera verification pipeline on every push.\n"
            "# Prerequisite: the pinned 'mz' binary on PATH — download the\n"
            "# release matching the manifest's [package] mozhi pin from\n"
            "# https://github.com/crossberry-in/mozhi/releases\n"
            "name: verify\n"
            "on: [push, pull_request]\n"
            "jobs:\n"
            "  verify:\n"
            "    runs-on: ubuntu-latest\n"
            "    steps:\n"
            "      - uses: actions/checkout@v4\n"
            "      - name: Install Mozhi " MOZHI_VERSION "\n"
            "        run: |\n"
            "          curl -fsSL -o mozhi.tar.gz https://github.com/crossberry-in/mozhi/releases/download/v" MOZHI_VERSION "/mozhi-" MOZHI_VERSION "-linux-x86_64.tar.gz\n"
            "          tar xzf mozhi.tar.gz\n"
            "          echo \"$PWD\" >> \"$GITHUB_PATH\"\n"
            "      - name: Verify\n"
            "        run: mz pkg verify --full --require-registry .\n"));
    }

    printf("created %s/\n", name.c_str());
    printf("  %-20s manifest ([package] name/version/main/type%s)\n",
           manifest_file.c_str(),
           use_mzpkg ? "/mozhi compat/[source]/[registry]" : "");
    printf("  %-20s pub fn hello, pub fn add, private helper\n", "src/main.mz");
    printf("  %-20s \n", ("tests/" + name + ".test.mz").c_str());
    if (layout_external)
        printf("  %-20s README.md, CHANGELOG.md, examples/demo.mz, "
               ".github/workflows/verify.yml\n", "tera layout:");

    /* tera: automatic verification on create (master prompt §8 step 0 —
     * structural checks + MZLib registry availability). Offline or an
     * unreachable registry is reported, never fatal at scaffold time. */
    printf("\nauto-verify (tera):\n");
    {
        Manifest lm = load_manifest(name);
        if (!lm.ok)
            printf("  manifest        FAIL %s\n", lm.error.c_str());
        else
            printf("  manifest        OK   (%s)\n", lm.manifest_file.c_str());
        vector<string> pub_fns, all_fns;
        string verr;
        int parsed = 0;
        if (list_exports(name, &pub_fns, &all_fns, &verr, &parsed))
            printf("  sources         OK   %d file(s) parsed\n", parsed);
        else
            printf("  sources         FAIL %s\n", verr.c_str());
        if (offline) {
            printf("  registry        SKIP (--offline)\n");
        } else {
            char rerr[256] = {0};
            if (mz_mzlib_health(rerr, sizeof(rerr)) != 1) {
                printf("  registry        WARN %s (mzlib.vercel.app unreachable "
                       "— rerun later or check MOZHI_MZLIB_URL)\n", rerr);
            } else {
                MzMzlibPackage rec;
                int av = mz_mzlib_name_available(name.c_str(), &rec, rerr,
                                                 sizeof(rerr));
                if (av == 1)
                    printf("  registry        OK   '%s' is available on "
                           "mzlib.vercel.app\n", name.c_str());
                else if (av == 0)
                    printf("  registry        WARN '%s' already exists on "
                           "mzlib.vercel.app (%s) — choose a different name "
                           "or plan a versioned update\n", name.c_str(),
                           rec.version);
                else
                    printf("  registry        WARN %s\n", rerr);
            }
        }
    }
    printf("next: mz pkg build %s   |   mz pkg verify --full %s\n", name.c_str(),
           name.c_str());
    return 0;
}

/* ------------------------------------------------------------------ */
/* mz pkg build --format mzx                                           */
/* ------------------------------------------------------------------ */

/* Read a binary file (up to cap bytes). Returns false on failure/oversize. */
static bool read_binary_file(const string& path, string* out, string* err) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { *err = "cannot open " + path; return false; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) { fclose(f); *err = "cannot stat " + path; return false; }
    if ((unsigned long long)sz > 64ull * 1024 * 1024) {
        fclose(f);
        *err = path + " exceeds the 64 MiB container payload cap";
        return false;
    }
    fseek(f, 0, SEEK_SET);
    out->resize((size_t)sz);
    size_t rd = sz ? fread(&(*out)[0], 1, (size_t)sz, f) : 0;
    fclose(f);
    if (rd != (size_t)sz) { *err = "read failed: " + path; return false; }
    return true;
}

/* --- single-command builds ([build] toolchain invocation) ----------- */

/* Run a toolchain argv via execvp — never a shell. stdout/stderr are
 * inherited so compiler diagnostics stream to the developer's terminal.
 * The child chdir()s into `workdir` so package-relative [build] paths
 * and build_command argv behave like a Makefile run in the package.
 * Returns 0 on success; on failure *err carries an actionable message. */
static int run_toolchain_argv(const vector<string>& args, const string& workdir,
                              string* err) {
    if (args.empty()) {
        *err = "empty [build] command";
        return -1;
    }
    vector<char*> argv;
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) {
        *err = "fork failed while starting the build toolchain";
        return -1;
    }
    if (pid == 0) {
        if (!workdir.empty() && chdir(workdir.c_str()) != 0) _exit(126);
        execvp(argv[0], argv.data());
        _exit(127); /* exec failed: toolchain missing */
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        *err = "waitpid failed for the build toolchain";
        return -1;
    }
    if (WIFEXITED(status)) {
        int code = WEXITSTATUS(status);
        if (code == 127) {
            *err = "toolchain '" + args[0] + "' not found (install it, or "
                   "set [build] build_command with an absolute interpreter "
                   "path)";
            return code;
        }
        if (code != 0) {
            *err = "toolchain '" + args[0] + "' exited with status " +
                   std::to_string(code);
            return code;
        }
        return 0;
    }
    if (WIFSIGNALED(status)) {
        *err = "toolchain '" + args[0] + "' killed by signal " +
               std::to_string(WTERMSIG(status));
        return -1;
    }
    *err = "toolchain '" + args[0] + "' did not terminate normally";
    return -1;
}

/* Expand [build] source/include patterns against the package directory.
 * Plain relative paths must exist; single-'*' globs match regular files
 * within one directory (never .so/.dylib artifacts, never hidden dot
 * files). Results are sorted for deterministic compile order. */
static bool expand_build_patterns(const string& dir,
                                  const vector<string>& patterns,
                                  vector<string>* out, string* err) {
    out->clear();
    for (const string& pat : patterns) {
        if (pat.empty() || pat[0] == '/') {
            *err = "[build] pattern '" + pat +
                   "' must be relative to the package directory";
            return false;
        }
        size_t star = pat.find('*');
        if (star == string::npos) {
            string joined = dir.empty() ? pat : dir + "/" + pat;
            struct stat st;
            if (stat(joined.c_str(), &st) != 0) {
                *err = "[build] path does not exist: " + pat +
                       " (resolved against the package directory)";
                return false;
            }
            out->push_back(joined);
            continue;
        }
        if (pat.find('*', star + 1) != string::npos) {
            *err = "[build] pattern '" + pat +
                   "' has more than one '*' (single-star globs only)";
            return false;
        }
        string head = pat.substr(0, star);
        string tail = pat.substr(star + 1);
        size_t slash = head.rfind('/');
        string sub = (slash == string::npos) ? "" : head.substr(0, slash);
        string prefix = (slash == string::npos) ? head : head.substr(slash + 1);
        string scan = sub.empty() ? dir : dir + "/" + sub;
        DIR* d = opendir(scan.c_str());
        if (!d) {
            *err = "[build] glob directory does not exist: " + sub;
            return false;
        }
        size_t before = out->size();
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            string name = e->d_name;
            if (name.empty() || name[0] == '.') continue;
            if (name.size() < prefix.size() + tail.size()) continue;
            if (name.compare(0, prefix.size(), prefix) != 0) continue;
            if (name.compare(name.size() - tail.size(), tail.size(), tail) != 0)
                continue;
            if (name.size() > 3 &&
                name.compare(name.size() - 3, 3, ".so") == 0)
                continue; /* never glob built artifacts into sources */
            string full = scan + "/" + name;
            struct stat st;
            if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            out->push_back(full);
        }
        closedir(d);
        if (out->size() == before) {
            *err = "[build] pattern '" + pat + "' matched no files";
            return false;
        }
        if (out->size() > 256) {
            *err = "[build] more than 256 sources matched";
            return false;
        }
    }
    std::sort(out->begin(), out->end());
    return true;
}

/* Copy a toolchain-produced shared library into the expected artifact
 * path (used for cargo cdylibs, which land in target/release/). */
static bool copy_shared_library(const string& src, const string& dst,
                                string* err) {
    string data;
    string rerr;
    if (!read_binary_file(src, &data, &rerr)) {
        *err = "cannot read the built library " + src + ": " + rerr;
        return false;
    }
    if (!write_file_atomic(dst, data)) {
        *err = "cannot write " + dst;
        return false;
    }
    return true;
}

/* Compile the module shared library from the [build] manifest section
 * (single-command `mz pkg build --format mzx`). Supported languages:
 * c, cpp, rust, go — or an explicit build_command argv for any other
 * toolchain. The artifact lands at build/<name>.so (or [build] output).
 * Runs only from the explicit developer build command; installation
 * never compiles anything. Returns 0 with *out_so set on success. */
static int build_module_library(const string& dir, const Manifest& m,
                                bool force, string* out_so, string* err) {
    string rel_out = m.build_output.empty()
                         ? "build/" + m.name + ".so"
                         : m.build_output;
    if (rel_out[0] == '/' || rel_out.find("..") != string::npos) {
        *err = "[build] output must be a relative path inside the package "
               "(no '..')";
        return 1;
    }
    string so = dir.empty() ? rel_out : dir + "/" + rel_out;
    struct stat st;
    if (stat(so.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
        if (!force) {
            *out_so = so;
            printf("pkg build: using existing %s (pass --rebuild to "
                   "recompile)\n", rel_out.c_str());
            return 0;
        }
    } else {
        size_t slash = rel_out.rfind('/');
        if (slash != string::npos) mkdirs(dir + "/" + rel_out.substr(0, slash));
    }

    if (!m.build_command.empty()) {
        /* explicit argv override: any language toolchain, still no shell */
        int rc = run_toolchain_argv(m.build_command, dir, err);
        if (rc != 0) return 1;
    } else if (m.build_language == "c" || m.build_language == "cpp") {
        if (m.build_sources.empty()) {
            *err = "[build] language '" + m.build_language +
                   "' needs a sources list, e.g. sources = [\"module/*.c\"]";
            return 1;
        }
        vector<string> sources;
        if (!expand_build_patterns(dir, m.build_sources, &sources, err)) return 1;
        vector<string> includes;
        if (!expand_build_patterns(dir, m.build_include, &includes, err)) return 1;
        vector<string> args;
        args.push_back(m.build_cc.empty()
                           ? (m.build_language == "cpp" ? "c++" : "cc")
                           : m.build_cc);
        if (m.build_language == "cpp") args.push_back("-std=c++17");
        args.push_back("-shared");
        args.push_back("-fPIC");
        args.push_back("-O2");
        for (const auto& f : m.build_flags) args.push_back(f);
        for (const auto& i : includes) {
            args.push_back("-I");
            args.push_back(i);
        }
        for (const auto& s : sources) args.push_back(s);
        args.push_back("-o");
        args.push_back(so);
        if (run_toolchain_argv(args, dir, err) != 0) return 1;
    } else if (m.build_language == "rust") {
        string rel_manifest =
            m.build_manifest.empty() ? "Cargo.toml" : m.build_manifest;
        if (rel_manifest[0] == '/' ||
            rel_manifest.find("..") != string::npos) {
            *err = "[build] manifest must be a relative path inside the "
                   "package (no '..')";
            return 1;
        }
        vector<string> args;
        args.push_back("cargo");
        args.push_back("build");
        args.push_back("--release");
        args.push_back("--manifest-path");
        args.push_back(dir.empty() ? rel_manifest : dir + "/" + rel_manifest);
        if (run_toolchain_argv(args, dir, err) != 0) return 1;
        /* locate the cdylib cargo produced (crate names use '_') */
        size_t mslash = rel_manifest.rfind('/');
        string msub = (mslash == string::npos) ? "" : rel_manifest.substr(0, mslash);
        string tdir = msub.empty() ? dir : dir + "/" + msub;
        tdir += "/target/release";
        string prefer = "lib";
        for (char ch : m.name) prefer += (ch == '-') ? '_' : ch;
        prefer += ".so";
        DIR* d = opendir(tdir.c_str());
        if (!d) {
            *err = "cargo produced no target/release directory (is the "
                   "crate configured as a cdylib?)";
            return 1;
        }
        vector<string> found;
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            string n = e->d_name;
            if (n.size() <= 4 || n.compare(0, 3, "lib") != 0) continue;
            if (n.compare(n.size() - 3, 3, ".so") == 0 ||
                n.compare(n.size() - 6, 6, ".dylib") == 0)
                found.push_back(tdir + "/" + n);
        }
        closedir(d);
        string pick;
        for (const auto& f : found) {
            if (f.size() >= prefer.size() &&
                f.compare(f.size() - prefer.size(), prefer.size(), prefer) == 0)
                pick = f;
        }
        if (pick.empty() && found.size() == 1) pick = found[0];
        if (pick.empty()) {
            *err = "cargo produced no unique cdylib in target/release "
                   "(add crate-type = [\"cdylib\"] and name the crate " +
                   m.name + ")";
            return 1;
        }
        if (!copy_shared_library(pick, so, err)) return 1;
    } else if (m.build_language == "go") {
        vector<string> args;
        args.push_back("go");
        args.push_back("build");
        args.push_back("-buildmode=c-shared");
        args.push_back("-o");
        args.push_back(so);
        args.push_back(dir.empty() ? "." : dir);
        if (run_toolchain_argv(args, dir, err) != 0) return 1;
    } else {
        *err = "unsupported [build] language '" + m.build_language +
               "' (supported: c, cpp, rust, go — or set build_command = "
               "[ ... ] for any other toolchain)";
        return 1;
    }

    /* post-check: the produced artifact is a real shared library */
    if (stat(so.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        *err = "[build] did not produce " + rel_out;
        return 1;
    }
    FILE* f = fopen(so.c_str(), "rb");
    unsigned char magic[4] = { 0, 0, 0, 0 };
    if (f) {
        if (fread(magic, 1, 4, f) != 4) {
            fclose(f);
            *err = "cannot read the built library " + rel_out;
            return 1;
        }
        fclose(f);
    }
    bool elf = magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' &&
               magic[3] == 'F';
    bool macho = (magic[0] == 0xcf && magic[1] == 0xfa && magic[2] == 0xed &&
                  magic[3] == 0xfe) ||
                 (magic[0] == 0xce && magic[1] == 0xfa && magic[2] == 0xed &&
                  magic[3] == 0xfe);
    if (!elf && !macho) {
        *err = "[build] produced " + rel_out +
               " which is not an ELF/Mach-O shared library";
        return 1;
    }
    *out_so = so;
    return 0;
}

/* mz pkg build --format mzx: compile the module from the [build]
 * section when the manifest configures a toolchain (single-command
 * build), then wrap the platform shared library (build/<name>.so) into
 * a verified MZX library container. This step validates the manifest
 * release configuration, embeds the declared export table as metadata
 * and never executes module code. */
static int pkg_build_mzx(const string& dir, const Manifest& m,
                         bool force_rebuild) {
    if (!m.release_enabled) {
        pkg_diag("PKG002", "[release] enabled = true is required for "
                 "--format mzx", "add the [release] section to mozhi.toml");
        return 1;
    }
    if (m.release_format != "mzx") {
        pkg_diag("PKG002", "manifest [release] format must be \"mzx\"", NULL);
        return 1;
    }
    if (m.mzx_module.empty() || m.mzx_exports.empty()) {
        pkg_diag("PKG002", "binary modules need [mzx] module and "
                 "[mzx.exports] declarations", NULL);
        return 1;
    }
    string so = dir + "/build/" + m.name + ".so";
    bool compiled_here = false;
    if (!m.build_language.empty() || !m.build_command.empty()) {
        string berr;
        string built;
        if (build_module_library(dir, m, force_rebuild, &built, &berr) != 0) {
            pkg_diag("BLD001", berr,
                     "check the [build] section of mozhi.toml (single-command "
                     "builds support c, cpp, rust, go, or an explicit "
                     "build_command = [ ... ] argv)");
            return 1;
        }
        so = built;
        compiled_here = true;
    }
    string payload;
    string rerr;
    if (!read_binary_file(so, &payload, &rerr)) {
        pkg_diag("BLD001",
                 "compiled module library missing or unreadable: " + rerr,
                 ("compile your language sources into build/" + m.name + ".so "
                  "first (C: cc -shared -fPIC, Rust: cargo build --release, "
                  "Go: go build -buildmode=c-shared), then run "
                  "'mz pkg build --format mzx'").c_str());
        return 1;
    }

    /* container metadata (values are charset-validated by the parser) */
    string meta = "{";
    meta += "\"name\":\"" + m.name + "\",";
    meta += "\"version\":\"" + m.version + "\",";
    meta += "\"module\":\"" + m.mzx_module + "\",";
    meta += "\"exports\":[";
    for (size_t i = 0; i < m.mzx_exports.size(); i++) {
        if (i) meta += ",";
        meta += "{\"name\":\"" + m.mzx_exports[i].first + "\",\"arity\":" +
                std::to_string(m.mzx_exports[i].second) + "}";
    }
    meta += "]}";

    char ebuf[512] = {0};
    size_t out_len = 0;
    /* Container platform stamp: the local platform triple by default.
     * MOZHI_MZX_PLATFORM overrides the STAMP for cross-build metadata
     * (e.g. a maintainer packaging on a linux-x86_64 CI host for a
     * linux-aarch64 target); the payload must really be built for that
     * target — pkg verify and every install/import check the platform
     * and fail closed on a lie. */
    const char* stamp_platform = mzx_platform_id();
    bool stamped_override = false;
    const char* plat_override = getenv("MOZHI_MZX_PLATFORM");
    if (plat_override && plat_override[0]) {
        stamp_platform = plat_override;
        stamped_override = true;
    }
    unsigned char* enc = mzx_container_encode(meta.c_str(), stamp_platform,
                                              (const unsigned char*)payload.data(),
                                              payload.size(), &out_len,
                                              ebuf, sizeof(ebuf));
    if (!enc) {
        pkg_diag("PKG012", string("MZX container encoding failed: ") + ebuf, NULL);
        return 1;
    }
    /* artifact name: [release.platforms] entry for the stamped platform
     * wins (so a plain `mz pkg build --format mzx` on each CI platform
     * produces exactly the filenames the install-time selector expects),
     * then the default [release] artifact / [mzx] entry. */
    string artifact;
    for (auto& p : m.release_platforms) {
        if (p.first == stamp_platform) { artifact = p.second; break; }
    }
    if (artifact.empty())
        artifact = m.release_artifact.empty() ? m.mzx_entry : m.release_artifact;
    if (artifact.empty()) artifact = m.name + ".mzx";
    if (artifact.compare(0, 4, "/") == 0 || artifact.find("..") != string::npos ||
        artifact.find('/') != string::npos ||
        artifact.size() < 5 ||
        artifact.compare(artifact.size() - 4, 4, ".mzx") != 0) {
        free(enc);
        pkg_diag("PKG002", "manifest [release] artifact must be a bare "
                 "'<name>.mzx' filename", NULL);
        return 1;
    }
    string out_path = dir + "/build/" + artifact;
    string content((const char*)enc, out_len);
    free(enc);
    if (!write_file_atomic(out_path, content)) {
        pkg_diag("PKG001", "cannot write " + out_path, NULL);
        return 1;
    }

    /* defense in depth: re-read and verify the written container */
    MzxContainer check;
    if (mzx_container_read(out_path.c_str(), &check, ebuf, sizeof(ebuf)) != 0) {
        remove(out_path.c_str()); /* refuse to leave a broken artifact behind */
        pkg_diag("PKG012", string("written container failed verification: ") + ebuf
                           + " — the broken artifact was deleted",
                 NULL);
        return 1;
    }
    int declared = check.export_count;
    mzx_container_free(&check);

    if (compiled_here)
        printf("compiled: [build] language %s (single-command build)\n",
               m.build_command.empty() ? m.build_language.c_str()
                                       : "build_command");
    printf("pkg build: %s %s — MZX library container written\n", m.name.c_str(),
           m.version.c_str());
    printf("module: %s (ABI 1, platform %s%s, %d declared export(s))\n",
           m.mzx_module.c_str(), stamp_platform,
           stamped_override ? " — stamped via MOZHI_MZX_PLATFORM" : "",
           declared);
    printf("container: %s (%zu bytes)\n", out_path.c_str(), out_len);
    printf("next: mz pkg verify %s   |   attach to a GitHub Release with a "
           ".sha256 sidecar\n", artifact.c_str());
    if (stamped_override) {
        printf("note: the payload was compiled for this host — make sure the "
               "binary really targets %s before publishing\n", stamp_platform);
    }
    return 0;
}

/* mz pkg verify/inspect on a .mzx container file (no code execution). */
static int pkg_verify_mzx_file(const string& path, bool inspect) {
    char ebuf[640] = {0};
    MzxContainer c;
    if (mzx_container_read(path.c_str(), &c, ebuf, sizeof(ebuf)) != 0) {
        pkg_diag("PKG012", string("MZX container verification failed: ") + ebuf,
                 "check the file integrity and its SHA-256 sidecar");
        return 1;
    }
    printf("%s: MZX library container %s %s\n",
           inspect ? "inspect" : "verify OK",
           c.name, c.version);
    printf("  module:    %s\n", c.module);
    printf("  format:    MZXL v%u, ABI v%u\n", c.fmt_version, c.abi_version);
    printf("  platform:  %s (this runtime: %s)\n", c.platform, mzx_platform_id());
    char hex[65];
    mzx_payload_sha256_hex(&c, hex);
    printf("  payload:   %zu bytes, sha256 %s\n", c.payload_size, hex);
    printf("  exports:   %d declared (authoritative table comes from "
           "mz_module_init at import)\n", c.export_count);
    for (int i = 0; i < c.export_count && i < 32; i++) {
        printf("    %s(%d)\n", c.exports[i].name, c.exports[i].arity);
    }
    if (c.export_count > 32) printf("    ... (%d more)\n", c.export_count - 32);
    if (inspect) {
        printf("  note: inspecting does not load or execute the module\n");
    } else {
        printf("  container integrity verified; module code was not executed\n");
    }
    mzx_container_free(&c);
    return 0;
}

static int pkg_sub_build(int argc, char** argv) {
    string arg, format = "source";
    bool rebuild = false;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--format" && i + 1 < argc) format = argv[++i];
        else if (a == "-f" && i + 1 < argc) format = argv[++i];
        else if (a == "--rebuild") rebuild = true;
        else if (arg.empty()) arg = a;
        else {
            pkg_diag("CLI003", "unexpected argument '" + a + "'", NULL);
            return 1;
        }
    }
    if (arg.empty()) {
        pkg_diag("CLI003", "'mz pkg build' needs a package name or directory",
                 "example: mz pkg build math   |   mz pkg build ./my-package");
        return 1;
    }
    if (format != "source" && format != "mzx") {
        pkg_diag("BLD001",
                 "--format " + format + " is not supported: use 'source' or 'mzx'",
                 "use --format source (validates the package and records its "
                 "exports) or --format mzx (wraps a compiled module into an "
                 "MZX library container)");
        return 1;
    }
    string err;
    string dir = resolve_pkg_dir_arg(arg, &err);
    if (dir.empty()) {
        pkg_diag("PKG003", err, "install it first or pass the package directory");
        return 1;
    }
    Manifest m = load_manifest(dir);
    if (!m.ok) {
        pkg_diag("PKG002", m.error, NULL);
        return 1;
    }
    if (format == "mzx") {
        return pkg_build_mzx(dir, m, rebuild);
    }
    vector<string> pub_fns, all_fns;
    int parsed_files = 0;
    if (!list_exports(dir, &pub_fns, &all_fns, &err, &parsed_files)) {
        pkg_diag("PKG014", err, "fix the parse errors above and rebuild");
        return 1;
    }
    string build_dir = dir + "/build";
    mkdirs(build_dir);
    string summary;
    summary += "# build summary generated by 'mz pkg build --format source'\n";
    summary += "name = \"" + m.name + "\"\n";
    summary += "version = \"" + m.version + "\"\n";
    summary += "entry = \"" + m.main + "\"\n";
    summary += "type = \"" + (m.type.empty() ? "library" : m.type) + "\"\n";
    summary += "built_at = \"" + now_iso() + "\"\n\n";
    summary += "[exports]\n";
    for (auto& f : pub_fns) summary += "fn = \"" + f + "\"\n";
    if (pub_fns.empty()) summary += "# no pub fn declared — all functions stay visible\n";
    if (!write_file_atomic(build_dir + "/summary.toml", summary)) {
        pkg_diag("PKG001", "cannot write build/summary.toml", NULL);
        return 1;
    }
    printf("pkg build: %s %s — %d source file(s) parsed, %zu function(s), %zu pub export(s)\n",
           m.name.c_str(), m.version.c_str(),
           parsed_files, all_fns.size(), pub_fns.size());
    printf("summary: %s/build/summary.toml\n", dir.c_str());
    return 0;
}

/* ------------------------------------------------------------------ */
/* tera verification pipeline (mz pkg verify --full)                   */
/* ------------------------------------------------------------------ */
/* Master-prompt §8: every newly created or updated package runs a fixed
 * check pipeline; a failed mandatory check blocks publishing and the
 * package must never be presented as verified when any mandatory check
 * did not pass. Each check records a machine-readable result in
 * build/verify-report.json (+ a human .md table).
 *
 *   V01 manifest          (mandatory)  manifest valid + form reported
 *   V02 source            (mandatory)  every source file parses
 *   V03 dependencies      (mandatory)  declared deps resolvable
 *   V04 build             (mandatory)  source summary or MZX artifact
 *   V05 mzx structure     (mandatory*) container integrity
 *   V06 abi               (mandatory*) ABI level loadable
 *   V07 exports/api       (mandatory*) container exports == manifest
 *   V08 checksums         (mandatory)  sha256 sidecar written
 *   V09 unit tests        (mandatory*) mozhi test <pkg>/tests
 *   V10 integration tests (mandatory*) tests/integration scripts
 *   V11 compatibility     (mandatory*) [package] mozhi constraint
 *   V12 security          (mandatory)  secrets/symlinks/oversize scan
 *   V13 architecture      (mandatory*) platform stamp vs [targets]
 *   V14 reproducible      (advisory*)  rebuild twice, compare hash
 *   V15 installation test (mandatory*) temp-scope install + import
 *   V16 final artifact    (mandatory*) re-verify the final artifact
 *   VRG registry          (mandatory when --require-registry)
 *
 * (*) checks marked * apply only to packages of that shape (an MZX
 * check is skip for a pure-source package; unit tests are skip when the
 * package declares no tests). A skipped check never counts as a pass.
 */

struct VerifyCheck {
    string id, title, status;    /* pass | fail | warn | skip          */
    bool mandatory;
    string detail;
};

struct VerifyOpts {
    bool require_registry = false;
    bool strict_reproducible = false;
    bool offline = false;
};

/* Streaming SHA-256 of a file (vendored RFC 6234 implementation, same
 * primitive the MZX container encoder uses). */
static bool sha256_file_hex(const string& path, char out[65], string* err) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { *err = "cannot open " + path; return false; }
    SHA256Context ctx;
    SHA256Reset(&ctx);
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        SHA256Input(&ctx, buf, (unsigned int)n);
    bool ferr = ferror(f) != 0;
    fclose(f);
    if (ferr) { *err = "read failed: " + path; return false; }
    uint8_t digest[SHA256HashSize];
    if (SHA256Result(&ctx, digest) != shaSuccess) {
        *err = "sha256 computation failed for " + path;
        return false;
    }
    static const char* hexd = "0123456789abcdef";
    for (int i = 0; i < SHA256HashSize; i++) {
        out[i * 2] = hexd[digest[i] >> 4];
        out[i * 2 + 1] = hexd[digest[i] & 0xF];
    }
    out[64] = 0;
    return true;
}

static string self_exe_path() {
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return "mozhi"; /* fall back to PATH resolution */
    buf[n] = 0;
    return string(buf);
}

/* Re-exec this exact interpreter binary on an argv (never a shell) in
 * `workdir` with an optional env override. Used by the verification
 * pipeline to run package unit tests and the installation import probe
 * with the same binary the developer invoked. */
static int run_self_argv(const vector<string>& args, const string& workdir,
                         const char* env_key, const char* env_val,
                         string* err) {
    vector<string> full;
    full.push_back(self_exe_path());
    for (auto& a : args) full.push_back(a);
    pid_t pid = fork();
    if (pid < 0) { *err = "fork failed"; return -1; }
    if (pid == 0) {
        if (chdir(workdir.c_str()) != 0) _exit(126);
        if (env_key && env_val) setenv(env_key, env_val, 1);
        vector<char*> argv;
        for (auto& a : full) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(NULL);
        execv(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) {
        *err = "verification child killed by signal " +
               std::to_string(WTERMSIG(status));
        return -1;
    }
    *err = "verification child did not terminate normally";
    return -1;
}

/* Security scan: symlinks escaping the package, files over the 8 MiB
 * install cap, and credential patterns in text files. Never executes
 * package content. */
static void scan_pkg_security(const string& dir, const string& rel,
                              vector<string>* problems, vector<string>* notes,
                              int* files_scanned) {
    static const char* SECRETS[] = {
        "BEGIN RSA PRIVATE KEY", "BEGIN PRIVATE KEY",
        "BEGIN OPENSSH PRIVATE KEY", "BEGIN EC PRIVATE KEY",
        "ghp_", "github_pat_", NULL};
    string full = rel.empty() ? dir : dir + "/" + rel;
    struct stat st;
    if (lstat(full.c_str(), &st) != 0) return;
    if (S_ISLNK(st.st_mode)) {
        problems->push_back("symlink in package tree: " + rel);
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        (*files_scanned)++;
        if (st.st_size > 8L * 1024 * 1024) {
            problems->push_back("file exceeds the 8 MiB package limit: " + rel);
            return;
        }
        if (st.st_mode & S_IXUSR)
            notes->push_back("file carries an executable bit: " + rel);
        if (st.st_size > 0) {
            string text = read_file(full, 64 * 1024);
            for (int i = 0; SECRETS[i]; i++) {
                if (text.find(SECRETS[i]) != string::npos) {
                    problems->push_back("possible credential in " + rel +
                                        " (pattern \"" + SECRETS[i] + "\")");
                    break;
                }
            }
        }
        return;
    }
    /* top-level build/ output is regenerated, not published source */
    if (rel == "build") return;
    DIR* d = opendir(full.c_str());
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        string name = e->d_name;
        if (name == "." || name == "..") continue;
        string child_rel = rel.empty() ? name : rel + "/" + name;
        scan_pkg_security(dir, child_rel, problems, notes, files_scanned);
    }
    closedir(d);
}

/* Collect *.mz files directly inside one directory (sorted). */
static vector<string> list_mz_files(const string& path) {
    vector<string> out;
    DIR* d = opendir(path.c_str());
    if (!d) return out;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        string name = e->d_name;
        size_t len = name.size();
        if (len > 3 && name.compare(len - 3, 3, ".mz") == 0) {
            struct stat st;
            if (stat((path + "/" + name).c_str(), &st) == 0 &&
                S_ISREG(st.st_mode))
                out.push_back(name);
        }
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

/* True when no mandatory check recorded a failure so far. */
static bool checks_have_no_mandatory_failure(const vector<VerifyCheck>& checks) {
    for (auto& c : checks)
        if (c.status == "fail" && c.mandatory) return false;
    return true;
}

/* The pipeline itself. Returns 0 when the package is verified (no
 * mandatory failure), 1 otherwise. */
static int verify_full(const string& dir, const Manifest& m,
                       const VerifyOpts& opts, string* out_json,
                       string* out_md, string* out_summary) {
    vector<VerifyCheck> checks;
    auto add = [&](const char* id, const char* title, const char* status,
                   bool mandatory, const string& detail) {
        checks.push_back({id, title, status, mandatory, detail});
    };
    auto fail_at = [&](size_t i, const string& why) {
        checks[i].status = "fail";
        checks[i].detail = why;
    };

    /* V01 manifest ---------------------------------------------------- */
    add("V01", "manifest", "pass", true,
        m.manifest_file + (m.manifest_canonical
                               ? " (tera canonical form)"
                               : (m.manifest_file == "package.toml"
                                      ? " (legacy name — migrate to mzpkg.toml)"
                                      : "")));

    /* V02 source ------------------------------------------------------ */
    {
        checks.push_back({"V02", "source", "pass", true, ""});
        vector<string> pub_fns, all_fns;
        string err2;
        int parsed = 0;
        if (!list_exports(dir, &pub_fns, &all_fns, &err2, &parsed)) {
            fail_at(checks.size() - 1, err2);
        } else {
            checks.back().detail = std::to_string(parsed) +
                                   " source file(s) parsed, " +
                                   std::to_string(pub_fns.size()) +
                                   " pub export(s)";
        }
    }

    /* V03 dependencies ------------------------------------------------ */
    {
        checks.push_back({"V03", "dependencies", "pass", true, ""});
        if (m.dependencies.empty()) {
            checks.back().status = "pass";
            checks.back().detail = "no dependencies declared";
        } else {
            vector<string> missing;
            for (auto& dep : m.dependencies) {
                if (!dir_exists(string(local_packages_root()) + "/" + dep.first) &&
                    !dir_exists(packages_root() + "/" + dep.first) &&
                    !dir_exists("./.mozhi/packages/" + dep.first))
                    missing.push_back(dep.first);
            }
            if (!missing.empty()) {
                string why = "unresolved: ";
                for (size_t i = 0; i < missing.size(); i++)
                    why += (i ? ", " : "") + missing[i];
                fail_at(checks.size() - 1, why);
            } else {
                checks.back().detail =
                    std::to_string(m.dependencies.size()) +
                    " dependency(ies) resolvable";
            }
        }
    }

    /* V04 build + artifact bookkeeping -------------------------------- */
    string artifact_path;   /* absolute-ish package-relative            */
    char artifact_sha[65] = {0};
    string build_err;
    bool is_mzx = m.release_enabled && m.release_format == "mzx";
    {
        checks.push_back({"V04", "build", "pass", true, ""});
        string fmt = is_mzx ? "mzx" : "source";
        if (is_mzx) {
            int rc = pkg_build_mzx(dir, m, false);
            if (rc != 0) {
                fail_at(checks.size() - 1,
                        "mzx build failed (see the diagnostics above)");
            } else {
                string artifact = m.release_artifact.empty()
                                      ? (m.mzx_entry.empty()
                                             ? m.name + ".mzx"
                                             : m.mzx_entry)
                                      : m.release_artifact;
                artifact_path = dir + "/build/" + artifact;
                checks.back().detail = "MZX artifact " + artifact;
            }
        } else {
            /* source build: same summary `mz pkg build --format source`
             * writes (kept byte-compatible) */
            vector<string> pub_fns, all_fns;
            string err2;
            int parsed = 0;
            if (!list_exports(dir, &pub_fns, &all_fns, &err2, &parsed)) {
                fail_at(checks.size() - 1, "source build failed: " + err2);
            } else {
                string build_dir = dir + "/build";
                mkdirs(build_dir);
                string summary;
                summary +=
                    "# build summary generated by the tera verification pipeline\n";
                summary += "name = \"" + m.name + "\"\n";
                summary += "version = \"" + m.version + "\"\n";
                summary += "entry = \"" + m.main + "\"\n";
                summary += "type = \"" + (m.type.empty() ? "library" : m.type) + "\"\n";
                summary += "built_at = \"" + now_iso() + "\"\n\n";
                summary += "[exports]\n";
                for (auto& f : pub_fns) summary += "fn = \"" + f + "\"\n";
                if (pub_fns.empty())
                    summary += "# no pub fn declared — all functions stay visible\n";
                if (!write_file_atomic(build_dir + "/summary.toml", summary)) {
                    fail_at(checks.size() - 1, "cannot write build/summary.toml");
                } else {
                    checks.back().detail =
                        "source summary (" + std::to_string(parsed) +
                        " file(s), " + std::to_string(pub_fns.size()) +
                        " pub export(s))";
                }
            }
        }
        (void)build_err;
    }

    /* V05/V06/V07/V13/V16 (MZX-shape checks) -------------------------- */
    int artifact_container_ok = 0;
    if (is_mzx && !artifact_path.empty()) {
        MzxContainer c;
        char ebuf[640] = {0};
        if (mzx_container_read(artifact_path.c_str(), &c, ebuf, sizeof(ebuf)) != 0) {
            add("V05", "mzx structure", "fail", true,
                string("container verification failed: ") + ebuf);
        } else {
            artifact_container_ok = 1;
            add("V05", "mzx structure", "pass", true,
                "MZXL v" + std::to_string(c.fmt_version) + ", " +
                std::to_string(c.payload_size) + " payload bytes");

            /* V06 abi: the container stamp must be loadable by this
             * runtime. The manifest [mzx] abi declares which init the
             * MODULE implements (informational — the encoder stamps
             * MZX_ABI_LATEST and the loader falls back to v1 init for
             * v1 descriptors), so a declared "1" under a v2 stamp is
             * the documented fallback, not a mismatch. */
            checks.push_back({"V06", "abi", "pass", true, ""});
            if (c.abi_version < 1 || c.abi_version > MZX_ABI_LATEST) {
                fail_at(checks.size() - 1,
                        "container ABI v" + std::to_string(c.abi_version) +
                            " is not loadable by this runtime (supports v1..v" +
                            std::to_string(MZX_ABI_LATEST) + ")");
            } else {
                checks.back().detail =
                    "ABI v" + std::to_string(c.abi_version) +
                    " loadable (runtime supports v1..v" +
                    std::to_string(MZX_ABI_LATEST) + ")" +
                    (m.mzx_abi.empty()
                         ? ""
                         : ("; module binding declared as v" + m.mzx_abi));
            }

            /* V07 exports vs [mzx.exports] */
            checks.push_back({"V07", "exports/api", "pass", true, ""});
            bool exports_match = true;
            string export_why;
            if ((size_t)c.export_count != m.mzx_exports.size()) {
                exports_match = false;
                export_why = "container declares " +
                             std::to_string(c.export_count) +
                             " export(s), manifest declares " +
                             std::to_string(m.mzx_exports.size());
            } else {
                for (int i = 0; i < c.export_count && exports_match; i++) {
                    bool found = false;
                    for (auto& ex : m.mzx_exports) {
                        if (ex.first == c.exports[i].name) {
                            found = true;
                            if (ex.second >= 0 && ex.second != c.exports[i].arity) {
                                export_why = "export '" + ex.first +
                                             "' arity mismatch (manifest " +
                                             std::to_string(ex.second) +
                                             ", container " +
                                             std::to_string(c.exports[i].arity) + ")";
                                exports_match = false;
                            }
                            break;
                        }
                    }
                    if (!found) {
                        export_why = "container export '" +
                                     string(c.exports[i].name) +
                                     "' is not declared in [mzx.exports]";
                        exports_match = false;
                    }
                }
            }
            if (!exports_match) fail_at(checks.size() - 1, export_why);
            else checks.back().detail =
                     std::to_string(c.export_count) +
                     " export(s) match the manifest declaration";

            /* V13 architecture: platform stamp vs [targets] */
            checks.push_back({"V13", "architecture", "pass", true, ""});
            string stamp = c.platform;
            if (!stamp[0]) {
                fail_at(checks.size() - 1, "container has no platform stamp");
            } else if (!m.target_archs.empty()) {
                /* stamp is a platform triple: linux-x86_64 — compare the
                 * trailing architecture segment */
                string stamp_arch = stamp;
                size_t dash = stamp.rfind('-');
                if (dash != string::npos) stamp_arch = stamp.substr(dash + 1);
                if (stamp_arch == "arm64") stamp_arch = "aarch64";
                bool known = false;
                for (auto& a : m.target_archs) {
                    string n;
                    for (char ch : a) n.push_back((char)tolower((unsigned char)ch));
                    if (n == "arm64") n = "aarch64";
                    if (n == stamp_arch) known = true;
                }
                if (known) checks.back().detail =
                               "container platform " + stamp +
                               " is declared in [targets]";
                else fail_at(checks.size() - 1,
                             "container platform " + stamp +
                                 " is not declared in [targets] architectures — "
                                 "never claim portability the artifact does not have");
            } else {
                checks.back().detail =
                    "container platform " + stamp +
                    " (no [targets] declared — package is platform-specific)";
            }
            mzx_container_free(&c);
        }
        if (!artifact_container_ok)
            add("V16", "final artifact", "skip", true,
                "not reached (container failed earlier checks)");
    }

    /* V08 checksums ---------------------------------------------------- */
    {
        checks.push_back({"V08", "checksums", "pass", true, ""});
        string build_dir = dir + "/build";
        mkdirs(build_dir);
        string sidecar;
        if (is_mzx && !artifact_path.empty() && artifact_container_ok) {
            string err2;
            if (!sha256_file_hex(artifact_path, artifact_sha, &err2)) {
                fail_at(checks.size() - 1, err2);
            } else {
                sidecar += string(artifact_sha) + "  build/" +
                           artifact_path.substr(artifact_path.rfind('/') + 1) + "\n";
            }
        } else if (!is_mzx) {
            /* hash the package sources (manifest + every source file) */
            vector<string> rels;
            if (m.manifest_file[0]) rels.push_back(m.manifest_file);
            rels.push_back(m.main);
            for (auto& r : rels) {
                string err2;
                char h[65];
                if (!sha256_file_hex(dir + "/" + r, h, &err2)) {
                    fail_at(checks.size() - 1, err2);
                    sidecar.clear();
                    break;
                }
                sidecar += string(h) + "  " + r + "\n";
            }
            if (checks.back().status == "pass")
                checks.back().detail = "manifest + entry hashed";
        } else {
            checks.back().status = "skip";
            checks.back().detail = "no artifact (build failed earlier)";
        }
        if (!sidecar.empty() && checks.back().status == "pass") {
            if (!write_file_atomic(build_dir + "/checksums-sha256.txt", sidecar))
                fail_at(checks.size() - 1, "cannot write build/checksums-sha256.txt");
        }
    }

    /* V09 unit tests --------------------------------------------------- */
    {
        checks.push_back({"V09", "unit tests", "skip", true, ""});
        string tests_dir = dir + "/tests";
        vector<string> test_files = list_mz_files(tests_dir);
        if (test_files.empty()) {
            checks.back().detail =
                "no tests/ directory with *.test.mz — declare tests for "
                "publishing quality (advisory for now)";
        } else {
            string err2;
            /* the child chdir()s into the package directory; keep the
             * argument workdir-relative */
            int rc = run_self_argv({"test", "tests"}, dir, NULL, NULL, &err2);
            if (rc == 0) {
                checks.back().status = "pass";
                checks.back().detail = std::to_string(test_files.size()) +
                                       " test file(s) passed";
            } else {
                fail_at(checks.size() - 1,
                        err2.empty() ? std::to_string(test_files.size()) +
                                           " test file(s), failures above" : err2);
            }
        }
    }

    /* V10 integration tests -------------------------------------------- */
    {
        checks.push_back({"V10", "integration tests", "skip", true, ""});
        string integ = dir + "/tests/integration";
        vector<string> files = list_mz_files(integ);
        if (files.empty()) {
            checks.back().detail = "no tests/integration scripts declared";
        } else {
            int failed = 0;
            string first_err;
            for (auto& f : files) {
                string err2;
                int rc = run_self_argv({"run", "tests/integration/" + f}, dir,
                                       NULL, NULL, &err2);
                if (rc != 0) {
                    failed++;
                    if (first_err.empty()) first_err = f + ": " + err2;
                }
            }
            if (failed == 0) {
                checks.back().status = "pass";
                checks.back().detail = std::to_string(files.size()) +
                                       " integration script(s) passed";
            } else {
                fail_at(checks.size() - 1,
                        std::to_string(failed) + " of " +
                        std::to_string(files.size()) + " failed " + first_err);
            }
        }
    }

    /* V11 compatibility ------------------------------------------------- */
    {
        checks.push_back({"V11", "compatibility", "skip", false, ""});
        if (m.mozhi_req.empty()) {
            checks.back().detail =
                "no [package] mozhi constraint declared (recommended: "
                "mozhi = \"" MOZHI_VERSION "\")";
        } else {
            checks.back().status = "pass";
            checks.back().mandatory = true;
            checks.back().detail =
                "requires Mozhi " + m.mozhi_req + ", runtime is " +
                MOZHI_VERSION;
        }
    }

    /* V12 security ------------------------------------------------------ */
    {
        checks.push_back({"V12", "security", "pass", true, ""});
        vector<string> problems, notes;
        int scanned = 0;
        scan_pkg_security(dir, "", &problems, &notes, &scanned);
        if (!problems.empty()) {
            string why = problems[0] +
                         (problems.size() > 1
                              ? (" (+" + std::to_string(problems.size() - 1) +
                                 " more)")
                              : "");
            fail_at(checks.size() - 1, why);
        } else {
            checks.back().detail = std::to_string(scanned) +
                                   " file(s) scanned — no symlinks, no "
                                   "oversize files, no credential patterns" +
                                   (notes.empty()
                                        ? ""
                                        : ("; notes: " + notes[0]));
        }
    }

    /* V14 reproducible build (advisory unless --strict) ----------------- */
    if (is_mzx && !artifact_path.empty() && artifact_container_ok) {
        checks.push_back({"V14", "reproducible build", "skip", opts.strict_reproducible,
                          ""});
        char sha2[65] = {0};
        string err2;
        /* snapshot the first artifact, rebuild (forced), compare, then
         * restore the snapshot — the shipped artifact stays the one the
         * checksums were recorded against, even when the toolchain is
         * nondeterministic */
        string snapshot;
        bool have_snapshot = read_binary_file(artifact_path, &snapshot, &err2);
        int rc = have_snapshot ? pkg_build_mzx(dir, m, true) : 1;
        if (rc != 0) {
            fail_at(checks.size() - 1, "rebuild for comparison failed");
        } else if (!sha256_file_hex(artifact_path, sha2, &err2)) {
            fail_at(checks.size() - 1, err2);
        } else {
            bool identical = strcmp(sha2, artifact_sha) == 0;
            /* restore the shipped artifact either way */
            if (!write_file_atomic(artifact_path, snapshot)) {
                fail_at(checks.size() - 1,
                        "cannot restore the shipped artifact after the "
                        "rebuild comparison");
            } else if (identical) {
                checks.back().status = "pass";
                checks.back().detail = "rebuild produced an identical artifact";
            } else if (opts.strict_reproducible) {
                fail_at(checks.size() - 1,
                        "rebuild produced a different artifact (toolchain is "
                        "not deterministic)");
            } else {
                checks.back().status = "warn";
                checks.back().detail =
                    "rebuild differs from the first artifact (toolchain "
                    "nondeterminism — advisory; --strict makes this block); "
                    "the first artifact stays the shipped one";
            }
        }
    } else {
        add("V14", "reproducible build", "skip", opts.strict_reproducible,
            "applies to MZX artifacts only");
    }

    /* V15 installation test --------------------------------------------- */
    if (checks_have_no_mandatory_failure(checks)) {
        checks.push_back({"V15", "installation test", "skip", true, ""});
        char tmpl[] = "/tmp/mozhi-verify-XXXXXX";
        char* tmp = mkdtemp(tmpl);
        if (!tmp) {
            checks.back().detail = "cannot create temp scope (skipped)";
        } else {
            string tmpdir = tmp;
            string root = tmpdir + "/pkgroot";
            mkdirs(root + "/" + m.name);
            string err2;
            bool copied = copy_tree(dir, root + "/" + m.name, &err2, NULL);
            if (copied && is_mzx && !artifact_path.empty() &&
                artifact_container_ok) {
                /* mirror the binary-only install layout: `mz install`
                 * places the MZX artifact at the package root (the dev
                 * tree keeps it in build/) */
                string artifact_name =
                    artifact_path.substr(artifact_path.rfind('/') + 1);
                string data;
                string copy_err;
                if (!read_binary_file(artifact_path, &data, &copy_err) ||
                    !write_file_atomic(root + "/" + m.name + "/" + artifact_name,
                                       data)) {
                    copied = false;
                    err2 = "cannot stage the artifact into the installed "
                           "layout: " + copy_err;
                }
            }
            if (!copied) {
                fail_at(checks.size() - 1, "install copy failed: " + err2);
            } else {
                string probe = tmpdir + "/probe.mz";
                /* import statements use identifiers: hyphenated package
                 * names import via the underscore alias (the resolver
                 * maps demo_pkg -> demo-pkg) */
                string import_name = m.name;
                for (auto& ch : import_name)
                    if (ch == '-') ch = '_';
                write_file_atomic(probe,
                                  "import " + import_name +
                                      "\nprint(\"installation-test: " +
                                      import_name + " import OK\")\n");
                int rc = run_self_argv({"run", probe}, tmpdir, "MOZHI_PACKAGES",
                                       root.c_str(), &err2);
                remove_tree(tmpdir);
                if (rc == 0) {
                    checks.back().status = "pass";
                    checks.back().detail =
                        "imported from a clean temp scope (MOZHI_PACKAGES)";
                } else {
                    fail_at(checks.size() - 1,
                            err2.empty() ? "import probe failed (exit " +
                                               std::to_string(rc) + ")"
                                         : err2);
                }
            }
        }
    } else {
        add("V15", "installation test", "skip", true,
            "not run (earlier mandatory checks failed)");
    }

    /* V16 final artifact ------------------------------------------------- */
    if (is_mzx && artifact_container_ok) {
        checks.push_back({"V16", "final artifact", "pass", true, ""});
        MzxContainer c;
        char ebuf[640] = {0};
        if (mzx_container_read(artifact_path.c_str(), &c, ebuf, sizeof(ebuf)) != 0) {
            fail_at(checks.size() - 1,
                    string("final container verification failed: ") + ebuf);
        } else {
            char final_sha[65] = {0};
            string err2;
            mzx_container_free(&c);
            if (!sha256_file_hex(artifact_path, final_sha, &err2)) {
                fail_at(checks.size() - 1, err2);
            } else if (strcmp(final_sha, artifact_sha) != 0) {
                fail_at(checks.size() - 1,
                        "final artifact hash differs from the checksum record");
            } else {
                checks.back().detail = "container re-verified; checksum matches";
            }
        }
    }

    /* VRG registry (MZLib) ------------------------------------------------ */
    bool registry_reachable = false;
    {
        checks.push_back({"VRG", "registry (MZLib)", "skip",
                          opts.require_registry, ""});
        if (opts.offline) {
            checks.back().detail = "offline mode — registry check skipped";
        } else {
            char rerr[256] = {0};
            if (mz_mzlib_health(rerr, sizeof(rerr)) != 1) {
                checks.back().status = opts.require_registry ? "fail" : "warn";
                checks.back().detail = string(rerr);
            } else {
                registry_reachable = true;
                MzMzlibPackage rec;
                int av = mz_mzlib_name_available(m.name.c_str(), &rec, rerr,
                                                 sizeof(rerr));
                if (av == 1) {
                    checks.back().status = "pass";
                    checks.back().detail =
                        string("name '") + m.name +
                        "' is available on " + mz_mzlib_base();
                } else if (av == 0) {
                    if (rec.version == m.version) {
                        checks.back().status = "fail";
                        checks.back().detail =
                            string("'") + m.name + "' " + m.version +
                            " is already published on MZLib — never "
                            "overwrite a released version";
                    } else {
                        checks.back().status = "warn";
                        checks.back().detail =
                            string("previous version ") + rec.version +
                            " exists on MZLib; this build publishes " +
                            m.version;
                    }
                } else {
                    checks.back().status = opts.require_registry ? "fail" : "warn";
                    checks.back().detail = string(rerr);
                }
            }
        }
    }

    /* summarize --------------------------------------------------------- */
    int npass = 0, nfail = 0, nwarn = 0, nskip = 0, mand_fail = 0;
    for (auto& c : checks) {
        if (c.status == "pass") npass++;
        else if (c.status == "fail") {
            nfail++;
            if (c.mandatory) mand_fail++;
        } else if (c.status == "warn") nwarn++;
        else nskip++;
    }
    bool verified = mand_fail == 0;

    /* JSON report */
    {
        string j;
        j += "{\n";
        j += "  \"schema\": \"mozhi-verify-report/1\",\n";
        j += "  \"package\": {\"name\": \"" + json_escape(m.name) +
             "\", \"version\": \"" + json_escape(m.version) +
             "\", \"manifest\": \"" + json_escape(m.manifest_file) +
             "\", \"manifestCanonical\": " +
             (m.manifest_canonical ? "true" : "false") + "},\n";
        j += "  \"tool\": {\"mozhi\": \"" MOZHI_VERSION "\", \"platform\": \"" +
             json_escape(mzx_platform_id()) + "\"},\n";
        j += "  \"registry\": {\"base\": \"" + json_escape(mz_mzlib_base()) +
             "\", \"reachable\": " + (registry_reachable ? "true" : "false") +
             "},\n";
        j += "  \"checks\": [\n";
        for (size_t i = 0; i < checks.size(); i++) {
            auto& c = checks[i];
            j += "    {\"id\": \"" + c.id + "\", \"title\": \"" +
                 json_escape(c.title) + "\", \"status\": \"" + c.status +
                 "\", \"mandatory\": " + (c.mandatory ? "true" : "false") +
                 ", \"detail\": \"" + json_escape(c.detail) + "\"}";
            j += (i + 1 < checks.size()) ? ",\n" : "\n";
        }
        j += "  ],\n";
        j += "  \"summary\": {\"pass\": " + std::to_string(npass) +
             ", \"fail\": " + std::to_string(nfail) +
             ", \"warn\": " + std::to_string(nwarn) +
             ", \"skip\": " + std::to_string(nskip) +
             ", \"mandatoryFailures\": " + std::to_string(mand_fail) +
             ", \"verified\": " + (verified ? "true" : "false") + "},\n";
        j += "  \"generatedAt\": \"" + now_iso() + "\"\n";
        j += "}\n";
        *out_json = j;
    }

    /* markdown table */
    {
        string md;
        md += "# Verification report — " + m.name + " " + m.version + "\n\n";
        md += "Mozhi " MOZHI_VERSION " · " + now_iso() +
             " · verdict: " + (verified ? "VERIFIED" : "NOT VERIFIED") + "\n\n";
        md += "| id | check | status | mandatory | detail |\n|---|---|---|---|---|\n";
        for (auto& c : checks) {
            md += "| " + c.id + " | " + c.title + " | **" + c.status +
                  "** | " + (c.mandatory ? "yes" : "no") + " | " +
                  c.detail + " |\n";
        }
        md += "\n";
        *out_md = md;
    }

    *out_summary = std::to_string(npass) + " pass, " +
                   std::to_string(nfail) + " fail, " +
                   std::to_string(nwarn) + " warn, " +
                   std::to_string(nskip) + " skip" +
                   (verified ? " — verified"
                             : (" — NOT VERIFIED (" + std::to_string(mand_fail) +
                                " mandatory failure(s))"));

    /* human table */
    printf("verify --full: %s %s (%s)\n", m.name.c_str(), m.version.c_str(),
           m.manifest_file.c_str());
    for (auto& c : checks) {
        printf("  %-4s %-22s %-5s %s\n", c.id.c_str(), c.title.c_str(),
               c.status.c_str(), c.detail.c_str());
    }
    printf("summary: %s\n", out_summary->c_str());

    return verified ? 0 : 1;
}

static int pkg_sub_verify(int argc, char** argv) {
    bool full = false, offline = false, require_registry = false;
    bool strict = false;
    string arg0;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--full") full = true;
        else if (a == "--offline") offline = true;
        else if (a == "--require-registry") require_registry = true;
        else if (a == "--strict") strict = true;
        else if (arg0.empty()) arg0 = a;
        else {
            pkg_diag("CLI003", "unexpected argument '" + a + "'", NULL);
            return 1;
        }
    }
    if (arg0.empty()) {
        pkg_diag("CLI003", "'mz pkg verify' needs a package name, directory or "
                 ".mzx container file",
                 "example: mz pkg verify math | mz pkg verify ./build/mz-http.mzx | "
                 "mz pkg verify --full ./mypkg");
        return 1;
    }
    if (arg0.size() > 4 && arg0.compare(arg0.size() - 4, 4, ".mzx") == 0 &&
        file_exists(arg0)) {
        return pkg_verify_mzx_file(arg0, false);
    }
    string err;
    bool gs = false;
    string dir = resolve_pkg_dir_arg(arg0, &err, &gs);
    if (dir.empty()) {
        pkg_diag("PKG003", err, NULL);
        return 1;
    }
    Manifest m = load_manifest(dir);
    if (!m.ok) {
        pkg_diag("PKG002", m.error, NULL);
        return 1;
    }
    if (full) {
        VerifyOpts opts;
        opts.offline = offline;
        opts.require_registry = require_registry;
        opts.strict_reproducible = strict;
        string report_json, report_md, summary;
        mkdirs(dir + "/build");
        int rc = verify_full(dir, m, opts, &report_json, &report_md,
                             &summary);
        write_file_atomic(dir + "/build/verify-report.json", report_json);
        write_file_atomic(dir + "/build/verify-report.md", report_md);
        printf("report: %s/build/verify-report.json | %s/build/verify-report.md\n",
               dir.c_str(), dir.c_str());
        return rc;
    }
    if (!file_exists(dir + "/" + m.main)) {
        pkg_diag("PKG002", "manifest main entry '" + m.main + "' is missing", NULL);
        return 1;
    }
    vector<string> pub_fns, all_fns;
    int parsed_files = 0;
    if (!list_exports(dir, &pub_fns, &all_fns, &err, &parsed_files)) {
        pkg_diag("PKG014", err, NULL);
        return 1;
    }
    /* dependency presence check (local .pkg, global root or project) */
    int missing_deps = 0;
    for (auto& dep : m.dependencies) {
        if (!dir_exists(string(local_packages_root()) + "/" + dep.first) &&
            !dir_exists(packages_root() + "/" + dep.first) &&
            !dir_exists("./.mozhi/packages/" + dep.first)) {
            fprintf(stderr, "missing dependency: %s (from %s)\n",
                    dep.first.c_str(), dep.second.c_str());
            missing_deps++;
        }
    }
    if (missing_deps > 0) {
        pkg_diag("PKG004", "package has " + std::to_string(missing_deps) +
                 " uninstalled dependencies",
                 "run 'mz install <source-of-dependency>' or install the parent "
                 "package again");
        return 1;
    }
    printf("verify OK: %s %s — manifest, entry and %d source file(s) valid\n",
           m.name.c_str(), m.version.c_str(), parsed_files);
    return 0;
}

static int pkg_sub_inspect(int argc, char** argv) {
    if (argc < 1) {
        pkg_diag("CLI003", "'mz pkg inspect' needs a package name, directory or "
                 ".mzx container file",
                 "example: mz pkg inspect math   |   mz pkg inspect ./mypkg   |   "
                 "mz pkg inspect ./build/mz-http.mzx");
        return 1;
    }
    string arg = argv[0];
    if (arg.size() > 4 && arg.compare(arg.size() - 4, 4, ".mzx") == 0 &&
        file_exists(arg)) {
        return pkg_verify_mzx_file(arg, true);
    }
    string err;
    bool gs = false;
    string dir = resolve_pkg_dir_arg(arg, &err, &gs);
    if (dir.empty()) {
        /* fall back to 'mz info' semantics for installed names */
        char* argv2[1];
        argv2[0] = const_cast<char*>(arg.c_str());
        return cmd_pkg_info(1, argv2);
    }
    return pkg_info_for_dir(dir, gs);
}

static int pkg_sub_clean(int argc, char** argv) {
    (void)argc; (void)argv;
    int removed = 0;
    string roots[2] = { string(local_packages_root()), packages_root() };
    for (int r = 0; r < 2; r++) {
        const string& root = roots[r];
        DIR* d = opendir(root.c_str());
        if (d) {
            struct dirent* e;
            while ((e = readdir(d)) != NULL) {
                string n = e->d_name;
                if (n.rfind(".staging-", 0) == 0 || n.rfind(".backup-", 0) == 0 ||
                    n.rfind(".tmp-", 0) == 0) {
                    if (remove_tree(root + "/" + n)) removed++;
                }
            }
            closedir(d);
        }
    }
    printf("pkg clean: removed %d leftover staging directory(ies) from %s and %s\n",
           removed, string(local_packages_root()).c_str(), packages_root().c_str());
    return 0;
}

/* ------------------------------------------------------------------ */
/* mz pkg publish (tera master prompt §8-§9)                           */
/* ------------------------------------------------------------------ */
/* Pipeline: full verification (mandatory pass, else blocked) → artifact
 * + checksums + registry metadata bundle → idempotency check (never
 * overwrite a released version) → optional GitHub release + asset
 * upload (--repo, token via the standard env chain) → MZLib registry
 * metadata submission → availability re-check → publish report.
 *
 * The hosted MZLib registry currently serves no publish endpoint (see
 * docs/tera/MZLIB_API_NOTES.md — probed, documented missing API): the
 * submission attempt is recorded with its real HTTP status and the
 * metadata bundle is written for the backward-compatible GitHub-based
 * ingestion (dataMode: github). This is reported as "staged", never as
 * published. */

/* render the human verification summary as a JSON string fragment */
static string summary_as_json(const string& summary) {
    return "\"" + json_escape(summary) + "\"";
}

/* Minimal JSON field readers for the GitHub release response (fixed
 * scan, no JSON library). */
static string gh_json_string(const string& text, const char* key) {
    string pat = string("\"") + key + "\":";
    size_t k = text.find(pat);
    if (k == string::npos) return "";
    size_t q1 = text.find('"', k + pat.size());
    if (q1 == string::npos) return "";
    string out;
    for (size_t i = q1 + 1; i < text.size(); i++) {
        char c = text[i];
        if (c == '\\') { out.push_back(text[++i]); continue; }
        if (c == '"') break;
        out.push_back(c);
    }
    return out;
}

static long gh_json_int(const string& text, const char* key) {
    string pat = string("\"") + key + "\":";
    size_t k = text.find(pat);
    if (k == string::npos) return -1;
    return strtol(text.c_str() + k + pat.size(), NULL, 10);
}

/* Create one GitHub release (tag auto-created by GitHub when missing)
 * and upload the asset files. Returns 0 on full success. */
static int publish_github_release(const string& repo, const string& tag,
                                  const string& title, const string& body,
                                  const vector<string>& asset_paths,
                                  string* err, string* release_url) {
    char tokbuf[8192];
    const char* tsrc = NULL;
    const char* tok = mz_fetch_token(tokbuf, sizeof(tokbuf), &tsrc);
    if (!tok || !tok[0]) {
        *err = "no GitHub token found (set GITHUB_TOKEN / MOZHI_GH_TOKEN / "
               "GH_TOKEN / MOZHI_GITHUB_TOKEN, or ~/.mozhi/auth.json)";
        return -1;
    }
    if (repo.empty() || repo.find('/') == string::npos ||
        repo.find('/') != repo.rfind('/')) {
        *err = "--repo must be <owner>/<repo>";
        return -1;
    }
    string api = mz_fetch_github_api();
    string payload;
    payload += "{\"tag_name\":\"" + json_escape(tag) + "\",";
    payload += "\"name\":\"" + json_escape(title) + "\",";
    payload += "\"body\":\"" + json_escape(body) + "\",";
    payload += "\"prerelease\":true,\"generate_release_notes\":false}";
    char* text = NULL;
    MzFetchResult res;
    string url = api + "/repos/" + repo + "/releases";
    int got = mz_fetch_request("POST", url.c_str(), payload.c_str(),
                               payload.size(), "application/json",
                               "application/vnd.github+json",
                               1024 * 1024, &text, &res);
    if (!got) {
        *err = "release creation failed: no HTTP response (" +
               string(res.net_err[0] ? res.net_err : "transport error") + ")";
        return -1;
    }
    string body_text = text ? text : "";
    free(text);
    if (res.http_code < 200 || res.http_code >= 300) {
        *err = "release creation failed (HTTP " +
               std::to_string(res.http_code) + "): " +
               gh_json_string(body_text, "message");
        return -1;
    }
    long release_id = gh_json_int(body_text, "id");
    *release_url = gh_json_string(body_text, "html_url");
    string upload_url = gh_json_string(body_text, "upload_url");
    {
        size_t brace = upload_url.find('{');
        if (brace != string::npos) upload_url = upload_url.substr(0, brace);
    }
    if (release_id <= 0 || upload_url.empty()) {
        *err = "release created but the response lacked id/upload_url — "
               "upload the artifacts manually (" +
               ((*release_url).empty() ? url : *release_url) + ")";
        return -1;
    }
    for (auto& path : asset_paths) {
        string name = path.substr(path.rfind('/') + 1);
        string data;
        string rerr;
        if (!read_binary_file(path, &data, &rerr)) {
            *err = "cannot read asset " + path + ": " + rerr;
            return -1;
        }
        char* up_text = NULL;
        MzFetchResult up_res;
        string up = upload_url + "?name=" + name;
        int up_got = mz_fetch_request("POST", up.c_str(), data.c_str(),
                                      data.size(), "application/octet-stream",
                                      "application/vnd.github+json",
                                      256ull * 1024 * 1024, &up_text, &up_res);
        free(up_text);
        if (!up_got || up_res.http_code < 200 || up_res.http_code >= 300) {
            *err = "asset upload failed for " + name + " (HTTP " +
                   std::to_string(up_res.http_code) + ")";
            return -1;
        }
        printf("  released asset: %s (%zu bytes)\n", name.c_str(), data.size());
    }
    return 0;
}

static int pkg_sub_publish(int argc, char** argv) {
    string arg, repo, tag, registry = "mzlib";
    string format;                 /* explicit format override (reserved) */
    bool dry_run = false, require_registry = false, strict = false;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--dry-run") dry_run = true;
        else if (a == "--require-registry") require_registry = true;
        else if (a == "--strict") strict = true;
        else if (a == "--repo" && i + 1 < argc) repo = argv[++i];
        else if (a == "--tag" && i + 1 < argc) tag = argv[++i];
        else if (a == "--registry" && i + 1 < argc) registry = argv[++i];
        else if (a == "--format" && i + 1 < argc) { format = argv[++i]; (void)format; }
        else if (arg.empty() && a[0] != '-') arg = a;
        else {
            pkg_diag("CLI003", "unexpected argument '" + a + "'",
                     "usage: mz pkg publish <dir> [--repo owner/repo] [--tag vX.Y.Z] "
                     "[--format source|mzx] [--registry mzlib|none] [--dry-run] "
                     "[--require-registry] [--strict]");
            return 1;
        }
    }
    if (arg.empty()) {
        pkg_diag("CLI003", "'mz pkg publish' needs a package directory",
                 "example: mz pkg publish ./my-package --repo crossberry-in/my-package");
        return 1;
    }
    if (!registry.empty() && registry != "mzlib" && registry != "none") {
        pkg_diag("CLI003", "--registry must be 'mzlib' or 'none'", NULL);
        return 1;
    }
    string err;
    string dir = resolve_pkg_dir_arg(arg, &err);
    if (dir.empty()) {
        pkg_diag("PKG003", err, "pass the package directory");
        return 1;
    }
    Manifest m = load_manifest(dir);
    if (!m.ok) {
        pkg_diag("PKG002", m.error, NULL);
        return 1;
    }
    if (m.registry_publish == 0) {
        pkg_diag("PKG002",
                 "manifest [registry] publish = false — this package opts "
                 "out of publishing",
                 "remove the opt-out or change it to true to publish");
        return 1;
    }
    if (tag.empty()) tag = "v" + m.version;

    /* 1. full verification — a failed mandatory check blocks publishing */
    printf("publish %s %s — running the verification pipeline\n",
           m.name.c_str(), m.version.c_str());
    VerifyOpts opts;
    opts.offline = (registry == "none");
    /* publishing is a registry operation: the MZLib check (health +
     * version idempotency) is mandatory unless --registry none is the
     * explicit offline escape hatch */
    opts.require_registry = (registry != "none");
    opts.strict_reproducible = strict;
    string report_json, report_md, summary;
    mkdirs(dir + "/build");
    int vrc = verify_full(dir, m, opts, &report_json, &report_md, &summary);
    write_file_atomic(dir + "/build/verify-report.json", report_json);
    write_file_atomic(dir + "/build/verify-report.md", report_md);
    if (vrc != 0) {
        pkg_diag("PKG002",
                 "publish blocked: " + summary +
                     " — a failed mandatory check must block publishing",
                 "fix the failed checks above; the package is not verified "
                 "and must not be published");
        return 1;
    }

    /* 2. publish bundle */
    string bundle = dir + "/build/publish";
    mkdirs(bundle);
    vector<string> assets;
    string artifact_rel;
    bool is_mzx = m.release_enabled && m.release_format == "mzx";
    if (is_mzx) {
        /* artifact filename identical to the build/verify step */
        string artifact = m.release_artifact.empty()
                              ? (m.mzx_entry.empty() ? m.name + ".mzx"
                                                     : m.mzx_entry)
                              : m.release_artifact;
        string src = dir + "/build/" + artifact;
        string data;
        string rerr;
        if (!read_binary_file(src, &data, &rerr) ||
            !write_file_atomic(bundle + "/" + artifact, data)) {
            pkg_diag("PKG001", "cannot stage the artifact " + src, NULL);
            return 1;
        }
        artifact_rel = "build/" + artifact;
        assets.push_back(bundle + "/" + artifact);
    }
    /* checksums + verification report ship with every publish */
    {
        string cs = read_file(dir + "/build/checksums-sha256.txt");
        if (cs.empty()) {
            /* source packages: regenerate here from manifest + entry */
            char h[65];
            string err2;
            string side;
            if (sha256_file_hex(dir + "/" + m.manifest_file, h, &err2))
                side += string(h) + "  " + m.manifest_file + "\n";
            if (sha256_file_hex(dir + "/" + m.main, h, &err2))
                side += string(h) + "  " + m.main + "\n";
            cs = side;
        }
        write_file_atomic(bundle + "/checksums-sha256.txt", cs);
        assets.push_back(bundle + "/checksums-sha256.txt");
        write_file_atomic(bundle + "/verify-report.json", report_json);
        assets.push_back(bundle + "/verify-report.json");
    }

    /* registry metadata (MZLib package schema as served by /api/search) */
    string owner;
    if (!repo.empty()) {
        size_t slash = repo.find('/');
        owner = repo.substr(0, slash);
    }
    string meta;
    meta += "{\n";
    meta += "  \"name\": \"" + json_escape(m.name) + "\",\n";
    meta += "  \"owner\": \"" + json_escape(owner) + "\",\n";
    meta += "  \"fullName\": \"" + json_escape(repo) + "\",\n";
    meta += "  \"version\": \"" + json_escape(m.version) + "\",\n";
    meta += "  \"description\": \"" + json_escape(m.description) + "\",\n";
    meta += "  \"type\": \"" + json_escape(m.type.empty() ? "library" : m.type) +
            "\",\n";
    meta += "  \"install\": \"" +
            json_escape(repo.empty() ? "" : ("mz i github:" + repo)) + "\",\n";
    meta += "  \"manifestFile\": \"" + json_escape(m.manifest_file) + "\",\n";
    meta += "  \"verified\": false,\n";
    meta += "  \"artifact\": \"" + json_escape(artifact_rel) + "\",\n";
    meta += "  \"tag\": \"" + json_escape(tag) + "\",\n";
    meta += "  \"binaryOnlyMZX\": " + string(is_mzx ? "true" : "false") + ",\n";
    meta += "  \"abi\": " + std::to_string(m.mzx_abi.empty()
                                              ? 1
                                              : atoi(m.mzx_abi.c_str())) +
            ",\n";
    meta += "  \"platforms\": [";
    if (is_mzx) {
        char plat[64];
        snprintf(plat, sizeof(plat), "%s", mzx_platform_id());
        meta += "\"" + json_escape(plat) + "\"";
    }
    meta += "],\n";
    meta += "  \"mozhi\": \"" MOZHI_VERSION "\",\n";
    meta += "  \"generatedBy\": \"mz pkg publish (Mozhi " MOZHI_VERSION ")\"\n";
    meta += "}\n";
    write_file_atomic(bundle + "/registry-entry.json", meta);
    assets.push_back(bundle + "/registry-entry.json");
    printf("bundle: %s (registry-entry.json, checksums, verify report%s)\n",
           bundle.c_str(), assets.size() > 3 ? ", artifact" : "");

    /* 3. idempotency — never overwrite a released version (VRG already
     * verified this during publish's verify run; a same-version record
     * there made the pipeline fail, reaching here means it passed) */

    if (dry_run) {
        printf("dry-run: verification passed; bundle staged at %s\n", bundle.c_str());
        printf("dry-run: release %s would target %s\n", tag.c_str(),
               repo.empty() ? "<no --repo given>" : repo.c_str());
        return 0;
    }

    /* 4. GitHub release + asset upload (when --repo given) */
    string release_url;
    bool released = false;
    if (!repo.empty()) {
        string body;
        body += "Mozhi package release " + m.version + "\n\n";
        body += "Verification: " + summary + "\n\n";
        body += "Install: mz i github:" + repo + "\n";
        body += (is_mzx ? "Binary MZX artifact + checksums attached.\n"
                        : "Source package (pure .mz) + checksums attached.\n");
        int rc = publish_github_release(repo, tag, m.name + " " + m.version,
                                        body, assets, &err, &release_url);
        if (rc == 0) {
            released = true;
            printf("release: %s\n", release_url.c_str());
        } else {
            fprintf(stderr, "release: FAILED — %s\n", err.c_str());
        }
    } else {
        printf("release: skipped (--repo not given)\n");
    }

    /* 5. MZLib registry metadata submission */
    bool registry_published = false;
    if (registry != "none") {
        char rerr[256] = {0};
        char* response = NULL;
        int status = mz_mzlib_publish(meta.c_str(), &response, rerr, sizeof(rerr));
        free(response);
        if (status == 200 || status == 201) {
            registry_published = true;
            printf("registry: metadata accepted by %s\n", mz_mzlib_base());
        } else {
            printf("registry: MZLib publish API not implemented by the "
                   "hosted registry (HTTP %d%s%s) — documented missing API; "
                   "metadata staged in build/publish/registry-entry.json "
                   "for the GitHub-based ingestion (dataMode: github). See "
                   "docs/tera/MZLIB_API_NOTES.md\n",
                   status, status == 0 ? ", " : "", rerr);
        }
        /* 6. availability re-check */
        if (registry_published) {
            MzMzlibPackage rec;
            char aerr[256] = {0};
            int av = mz_mzlib_name_available(m.name.c_str(), &rec, aerr,
                                             sizeof(aerr));
            printf("registry availability: %s\n",
                   av == 0 ? "package visible on MZLib"
                           : (av == 1
                                  ? "not yet visible (catalog refresh pending)"
                                  : aerr));
        }
    }

    /* 7. publish report */
    {
        string j;
        j += "{\n  \"schema\": \"mozhi-publish-report/1\",\n";
        j += "  \"package\": {\"name\": \"" + json_escape(m.name) +
             "\", \"version\": \"" + json_escape(m.version) +
             "\", \"tag\": \"" + json_escape(tag) + "\"},\n";
        j += "  \"verification\": " + summary_as_json(summary) + ",\n";
        j += "  \"steps\": {\n";
        j += "    \"verify\": " + string(vrc == 0 ? "true" : "false") + ",\n";
        j += "    \"bundle\": true,\n";
        j += "    \"githubRelease\": " + string(released ? "true" : "false") + ",\n";
        j += "    \"registryMetadata\": " +
             string(registry_published ? "true" : "false") + "\n";
        j += "  },\n";
        j += "  \"releaseUrl\": \"" + json_escape(release_url) + "\",\n";
        j += "  \"registry\": \"" + json_escape(mz_mzlib_base()) + "\",\n";
        j += "  \"generatedAt\": \"" + now_iso() + "\"\n}\n";
        write_file_atomic(bundle + "/publish-report.json", j);
        printf("report: %s/publish-report.json\n", bundle.c_str());
    }
    if (released && registry_published) {
        printf("publish OK: %s %s is released and registered\n",
               m.name.c_str(), m.version.c_str());
        return 0;
    }
    if (released && !registry_published && registry != "none") {
        printf("publish staged: release succeeded; registry metadata is "
               "staged (MZLib publish API missing — documented limitation, "
               "not a silent success)\n");
        return 2;
    }
    if (!released && repo.empty() && registry != "none" && !registry_published) {
        printf("publish staged: bundle + verification complete; provide "
               "--repo to create the GitHub release\n");
        return 2;
    }
    return 1;
}

/* render the human verification summary as a JSON string fragment
 * (moved above pkg_sub_publish; retained definition site documented) */

/* ------------------------------------------------------------------ */
/* MZLib registry-aware install: `mz pkg add`                           */
/*                                                                      */
/* Package identity is publisher-qualified: `publisher/name` identifies */
/* exactly one immutable registry record. A bare `name` resolves the    */
/* official publisher first (crossberry-in, from the registry config);  */
/* when the official package is missing, alternative VERIFIED publishers */
/* are listed for an explicit choice — never installed automatically.   */
/* ------------------------------------------------------------------ */

static bool valid_publisher_id(const string& p) {
    if (p.empty() || p.size() > 100) return false;
    if (!((p[0] >= 'a' && p[0] <= 'z') || (p[0] >= 'A' && p[0] <= 'Z') ||
          (p[0] >= '0' && p[0] <= '9'))) {
        return false;
    }
    for (char c : p) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return false;
        }
    }
    return true;
}

/* Parse `name[@version]` or `publisher/name[@version]`. */
static bool parse_pkg_add_spec(const string& spec, string* publisher,
                               string* name, string* version, string* err) {
    *publisher = "";
    *name = "";
    *version = "";
    string body = spec;
    size_t at = body.find('@');
    if (at != string::npos) {
        *version = body.substr(at + 1);
        body = body.substr(0, at);
        if (version->empty()) {
            *err = "empty version in '" + spec + "'";
            return false;
        }
    }
    size_t slash = body.find('/');
    if (slash != string::npos) {
        *publisher = body.substr(0, slash);
        *name = body.substr(slash + 1);
        if (!valid_publisher_id(*publisher)) {
            *err = "invalid publisher id '" + *publisher +
                   "' (allowed: letters, digits, '-' and '_')";
            return false;
        }
        if (name->find('/') != string::npos) {
            *err = "too many '/' in '" + spec +
                   "' (expected publisher/name)";
            return false;
        }
    } else {
        *name = body;
    }
    if (!valid_pkg_name(*name)) {
        *err = "invalid package name '" + *name + "'";
        return false;
    }
    return true;
}

/* Extract the GitHub install source from an MZLib record: the registry's
 * documented `install` string (mz i github:<owner>/<repo>[#ref]) wins;
 * the record's fullName (owner/repo) is the fallback. */
static bool registry_github_source(const MzMzlibPackage& rec, string* src,
                                   string* why) {
    string install = rec.install;
    size_t g = install.find("github:");
    if (g != string::npos) {
        string rest = install.substr(g);
        size_t end = rest.find_first_of(" \t\"");
        if (end != string::npos) rest = rest.substr(0, end);
        /* github:<owner>/<repo>[@tag|#ref] */
        static const char* pat = "github:";
        string tail = rest.substr(strlen(pat));
        size_t slash = tail.find('/');
        size_t ref = tail.find_first_of("#@");
        bool shape_ok = slash != string::npos && slash > 0 &&
                        (ref == string::npos || ref > slash);
        if (shape_ok) {
            *src = rest;
            return true;
        }
    }
    if (rec.owner[0] && rec.full_name[0]) {
        string full(rec.full_name);
        size_t slash = full.find('/');
        if (slash != string::npos && slash > 0 &&
            full.find('/', slash + 1) == string::npos) {
            *src = "github:" + full;
            return true;
        }
    }
    *why = "registry record for '" + string(rec.name) +
           "' carries no usable GitHub install source";
    return false;
}

/* Print the alternative-publisher report and exit code 3 semantics. */
static int pkg_add_report_alternatives(const string& name,
                                       const string& official) {
    MzMzlibPackage results[20];
    int nres = 0;
    char rerr[256] = {0};
    if (mz_mzlib_search(name.c_str(), results, 20, &nres, rerr,
                        sizeof(rerr)) != 1) {
        pkg_diag("REG003", "registry unavailable while looking for '" +
                               name + "': " + string(rerr),
                 "try again when the registry is reachable");
        return 1;
    }
    MzMzlibPackage cands[20];
    int ncand = 0;
    for (int i = 0; i < nres && ncand < 20; i++) {
        MzMzlibPackage& p = results[i];
        if (name != p.name) continue;                 /* exact name only */
        if (!p.owner[0]) continue;                    /* anonymous rows  */
        if (p.owner == official) continue;            /* official absent */
        if (!p.verified) continue;                    /* trust policy    */
        cands[ncand++] = p;
    }
    if (ncand == 0) {
        printf("Package not found: %s\n", name.c_str());
        printf("No verified packages were found.\n");
        return 1;
    }
    printf("Official package not found: %s/%s\n", official.c_str(),
           name.c_str());
    printf("Alternative packages found:\n");
    for (int i = 0; i < ncand; i++) {
        MzMzlibPackage& p = cands[i];
        string plats;
        for (int k = 0; k < p.platform_count; k++) {
            if (k) plats += ", ";
            plats += p.platforms[k];
        }
        string abi_note = p.abi > 0 ? ", abi " + std::to_string(p.abi) : "";
        printf("  %d. %s/%s v%s (verified%s)\n", i + 1, p.owner, p.name,
               p.version, abi_note.c_str());
        if (p.description[0])
            printf("     %s\n", p.description);
        if (p.platform_count)
            printf("     platforms: %s\n", plats.c_str());
    }
    printf("\nNothing was installed. Alternative publishers are never "
           "installed automatically — choose one explicitly.\n");
    printf("To install: mz pkg add %s/%s\n", cands[0].owner, cands[0].name);
    return 3;   /* explicit user choice required */
}

/* Pre-flight compatibility gates against the registry metadata, before
 * anything is downloaded. */
static string pkg_add_preflight(const MzMzlibPackage& rec,
                                const string& wanted_publisher,
                                const string& pinned_version) {
    /* 1. trust policy: the record must be registry-verified */
    if (!rec.verified) {
        return "PKG018:registry record '" + string(rec.owner) + "/" +
               rec.name + "' is not verified by " + mz_regcfg_name();
    }
    /* 2. identity: the record's owner must match the requested publisher */
    if (rec.owner != wanted_publisher) {
        return "PKG017:registry serves '" + string(rec.owner) + "/" +
               rec.name + "', not '" + wanted_publisher + "/" + rec.name +
               "' — explicit publisher installs never fall back";
    }
    /* 3. version: the registry serves the latest released version */
    if (!pinned_version.empty() && pinned_version != rec.version) {
        return "PKG019:" + string(rec.owner) + "/" + rec.name +
               " serves version " + rec.version + ", not " + pinned_version +
               " (release-tag installs: mz install github:<owner>/<repo>@<tag>)";
    }
    /* 4. platform: binary-only artifacts must ship for this machine */
    if (rec.platform_count > 0) {
        bool ok = false;
        string declared;
        for (int i = 0; i < rec.platform_count; i++) {
            if (i) declared += ", ";
            declared += rec.platforms[i];
            if (strcmp(rec.platforms[i], mzx_platform_id()) == 0) ok = true;
        }
        if (!ok) {
            return "PKG013:package supports [" + declared + "] but this "
                   "machine is '" + string(mzx_platform_id()) + "'";
        }
    }
    /* 5. ABI: binary MZX records must fit this runtime's ABI */
    if (rec.abi > 0 && rec.abi != MZX_ABI_VERSION && rec.abi != MZX_ABI_LATEST) {
        return "PKG020:artifact ABI " + std::to_string(rec.abi) +
               " is not compatible with this runtime (ABI " +
               std::to_string(MZX_ABI_VERSION) + ")";
    }
    return "";
}

/* The `mz pkg add` command itself. */
int cmd_pkg_add(int argc, char** argv) {
    bool force = false;
    bool global_scope = false;
    bool allow_unverified = false;
    string root;
    string spec;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--force" || a == "-f") force = true;
        else if (a == "-g" || a == "--global") global_scope = true;
        else if (a == "--root" && i + 1 < argc) root = argv[++i];
        else if (a == "--allow-unverified") allow_unverified = true;
        else if (a == "--help" || a == "-h") {
            printf("usage: mz pkg add <name|publisher/name[@version]>\n"
                   "              [-g] [--force] [--root DIR] [--allow-unverified]\n\n"
                   "  mz pkg add datetime                     official package first\n"
                   "                                          (crossberry-in/datetime)\n"
                   "  mz pkg add developer-x/datetime         exact publisher identity\n"
                   "  mz pkg add developer-x/datetime@1.2.0   pinned version\n\n"
                   "Bare names resolve the official publisher from the registry\n"
                   "config. When it is missing, alternative VERIFIED publishers\n"
                   "are listed — one is installed only after you name it\n"
                   "explicitly (exit code 3 means 'choose and re-run').\n");
            return 0;
        }
        else if (!a.empty() && a[0] == '-') {
            pkg_diag("CLI003", "unknown pkg add option '" + a + "'",
                     "run 'mz pkg add --help' for the supported options");
            return 1;
        }
        else if (spec.empty()) spec = a;
        else {
            pkg_diag("CLI003", "'mz pkg add' takes exactly one package spec",
                     "install several sources with 'mz install <source>...'");
            return 1;
        }
    }
    if (spec.empty()) {
        pkg_diag("CLI003", "'mz pkg add' needs a package name",
                 "example: mz pkg add datetime   or   "
                 "mz pkg add crossberry-in/geom");
        return 1;
    }
    /* local paths keep the existing install pipeline untouched */
    if (spec[0] == '.' || spec[0] == '/' || file_exists(spec)) {
        return cmd_install(argc, argv);
    }
    string publisher, name, version, perr;
    if (!parse_pkg_add_spec(spec, &publisher, &name, &version, &perr)) {
        pkg_diag("CLI003", perr, "expected <name> or <publisher/name>[@version]");
        return 1;
    }
    /* an explicitly named publisher never triggers the alternatives path */
    bool explicit_publisher = !publisher.empty();
    /* registry configuration (dynamic, validated, cached) */
    char cerr[512] = {0};
    mz_regcfg_resolve(cerr, sizeof(cerr));
    if (cerr[0]) {
        printf("registry config: %s\n", cerr);
    }
    if (!mz_regcfg_enabled()) {
        pkg_diag("REG002", "registry '" + string(mz_regcfg_name()) +
                               "' is disabled by its configuration",
                 "enable it in the registry config document");
        return 1;
    }
    string official = mz_regcfg_publisher();
    if (publisher.empty()) publisher = official;

    /* resolve the identity through the registry search index: the same
     * package name may exist under several publishers (that is exactly
     * the namespace this command implements), so resolution always
     * matches BOTH the exact name and the publisher. */
    MzMzlibPackage results[20];
    int nres = 0;
    char rerr[256] = {0};
    if (mz_mzlib_search(name.c_str(), results, 20, &nres, rerr,
                        sizeof(rerr)) != 1) {
        pkg_diag("REG003", "registry '" + string(mz_regcfg_name()) +
                               "' is unreachable (" + string(rerr) + ")",
                 "the last-good registry config and caches stay in effect; "
                 "retry when the network is back");
        return 1;
    }
    MzMzlibPackage rec;
    memset(&rec, 0, sizeof(rec));
    bool found = false;
    for (int i = 0; i < nres; i++) {
        if (name != results[i].name) continue;           /* exact name only */
        if (explicit_publisher) {
            if (publisher != results[i].owner) continue; /* exact publisher */
        } else {
            if (results[i].owner != official) continue;  /* official first */
            if (!results[i].verified) continue;          /* trust policy   */
        }
        rec = results[i];
        found = true;
        break;
    }
    if (!found || rec.owner[0] == '\0') {
        if (explicit_publisher) {
            /* explicit publisher: NEVER fall back to other publishers,
             * never list alternatives — report the exact identity */
            pkg_diag("PKG017", "Package not found: " + publisher + "/" + name,
                     ("explicit publisher installs never fall back; "
                      "search: mz search " + name + " --publisher " + publisher).c_str());
            return 1;
        }
        /* official publisher missing -> alternative discovery */
        return pkg_add_report_alternatives(name, official);
    }
    /* record exists: gate identity, verification, version, platform, ABI */
    string gate = pkg_add_preflight(rec, publisher, version);
    if (!gate.empty()) {
        size_t colon = gate.find(':');
        string code = gate.substr(0, colon);
        string reason = gate.substr(colon + 1);
        if (code == "PKG018" && allow_unverified) {
            printf("warning: installing an unverified package at your "
                   "explicit request (--allow-unverified)\n");
        } else {
            string help;
            if (code == "PKG017")
                help = "identity is publisher-qualified; check the publisher id";
            else if (code == "PKG018")
                help = "override only with --allow-unverified (not recommended)";
            else if (code == "PKG019")
                help = "the registry serves the latest version; pin with "
                       "mz install github:<owner>/<repo>@<tag> for older tags";
            else if (code == "PKG013")
                help = "no artifact was downloaded for this platform";
            else if (code == "PKG020")
                help = "no compatible artifact exists for this runtime";
            pkg_diag(code.c_str(), reason, help.c_str());
            return 1;
        }
    }
    /* resolve the GitHub install source from the registry metadata */
    string src, swhy;
    if (!registry_github_source(rec, &src, &swhy)) {
        pkg_diag("PKG017", swhy,
                 "the registry record is incomplete; contact the publisher");
        return 1;
    }
    printf("registry: %s (%s) schema v%d\n", mz_regcfg_name(),
           mz_mzlib_base(), mz_regcfg_schema_version() > 0
                                ? mz_regcfg_schema_version() : 1);
    printf("identity: %s/%s@%s (%s)\n", rec.owner, rec.name, rec.version,
           rec.verified ? "verified" : "unverified");
    printf("source:   %s\n", src.c_str());
    if (rec.platform_count) {
        printf("platform: %s in [", mzx_platform_id());
        for (int i = 0; i < rec.platform_count; i++)
            printf("%s%s", i ? ", " : "", rec.platforms[i]);
        printf("]\n");
    }
    /* hand the verified identity to the existing package-manager
     * pipeline (release resolution, checksums, platform artifacts,
     * manifest validation, rollback — unchanged) */
    InstallCtx ctx;
    ctx.force = force;
    if (!root.empty()) {
        ctx.root = root;
        setenv("MOZHI_PACKAGES", root.c_str(), 1);
    } else if (global_scope) {
        ctx.root = packages_root();
    } else {
        ctx.root = local_packages_root();
    }
    ctx.global_scope = root.empty() ? global_scope : false;
    string err;
    int count = 0;
    if (!install_one(src, &ctx, &err, &count)) {
        /* install_one already emitted its own diagnostics; keep the
         * fail-closed contract: nothing reports success here */
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* `mz registry <show|status|refresh|verify>` — the dynamic registry     */
/* configuration commands (mz-docs registry.json bootstrap).            */
/* ------------------------------------------------------------------ */

static void registry_print_config(void) {
    MzRegConfig cfg;
    mz_regcfg_snapshot(&cfg);
    const char* ovr = getenv("MOZHI_MZLIB_URL");
    printf("registry:      %s\n", mz_regcfg_name());
    printf("api base:      %s\n", mz_mzlib_base());
    printf("publisher:     %s (official)\n", mz_regcfg_publisher());
    printf("schema:        %s\n", mz_regcfg_schema_version() > 0
               ? "v1 (validated)" : "none (built-in default)");
    printf("enabled:       %s\n", mz_regcfg_enabled() ? "yes" : "no");
    printf("source:        %s\n", mz_regcfg_source());
    if (mz_regcfg_fetched_at()[0])
        printf("fetched:       %s\n", mz_regcfg_fetched_at());
    if (mz_regcfg_from_cache())
        printf("mode:          offline — last known-good config\n");
    printf("last-good:     %s\n", mz_regcfg_cache_path());
    if (ovr && ovr[0])
        printf("override:      MOZHI_MZLIB_URL=%s\n", ovr);
}

static void registry_print_status(void) {
    char rerr[256] = {0};
    if (mz_mzlib_health(rerr, sizeof(rerr)) == 1) {
        printf("health:        ok (%s)\n", mz_mzlib_base());
    } else {
        printf("health:        unreachable (%s)\n",
               rerr[0] ? rerr : "no response");
    }
}

int cmd_registry(int argc, char** argv) {
    string sub = argc > 0 ? argv[0] : "show";
    if (sub == "--help" || sub == "-h" || sub == "help") {
        printf("usage: mz registry <show|status|refresh|verify>\n\n"
               "  show      resolved registry configuration\n"
               "  status    configuration + live health probe\n"
               "  refresh   re-fetch and re-validate the registry config\n"
               "  verify    full configuration trust checklist\n");
        return 0;
    }
    if (sub == "show") {
        char cerr[512] = {0};
        mz_regcfg_resolve(cerr, sizeof(cerr));
        registry_print_config();
        if (cerr[0]) printf("note:         %s\n", cerr);
        return 0;
    }
    if (sub == "status") {
        char cerr[512] = {0};
        mz_regcfg_resolve(cerr, sizeof(cerr));
        registry_print_config();
        registry_print_status();
        return 0;
    }
    if (sub == "refresh") {
        char rerr[512] = {0};
        int rc = mz_regcfg_refresh(rerr, sizeof(rerr));
        if (rc == 1) {
            printf("registry config refreshed:\n");
            registry_print_config();
            if (rerr[0]) printf("note:         %s\n", rerr);
            return 0;
        }
        pkg_diag("REG001", "registry config refresh failed: " + string(rerr),
                 "the last-known-good config stays in effect");
        return 1;
    }
    if (sub == "verify") {
        char cerr[512] = {0};
        int loaded = mz_regcfg_resolve(cerr, sizeof(cerr));
        MzRegConfig cfg;
        mz_regcfg_snapshot(&cfg);
        int fails = 0;
        struct { const char* name; bool ok; const char* detail; } checks[] = {
            { "config loaded", loaded == 1, loaded == 1 ? "validated"
                : (cerr[0] ? cerr : "built-in default only") },
            { "schema v1", cfg.schema_version == 1,
              cfg.schema_version == 1 ? "schema_version = 1" : "missing/unsupported" },
            { "https transport", strstr(cfg.package_url, "https://") == cfg.package_url,
              cfg.package_url },
            { "trusted host", loaded == 1,
              loaded == 1 ? "public DNS host, no private/loopback range"
                          : "not evaluated (no validated config)" },
            { "registry enabled", cfg.enabled != 0,
              cfg.enabled != 0 ? "registry.enabled = true" : "registry.enabled = false" },
            { "official publisher", cfg.default_publisher[0] != 0,
              cfg.default_publisher },
            { "api reachable", false, "" },
        };
        /* live probe fills its own row */
        char rerr[256] = {0};
        checks[6].ok = mz_mzlib_health(rerr, sizeof(rerr)) == 1;
        checks[6].detail = checks[6].ok ? mz_mzlib_base()
            : (rerr[0] ? rerr : "no response");
        for (auto& c : checks) {
            printf("  [%s] %-18s %s\n", c.ok ? "ok" : "FAIL", c.name, c.detail);
            if (!c.ok) fails++;
        }
        if (fails)
            printf("%d check(s) failed\n", fails);
        else
            printf("all checks passed (%d)\n",
                   (int)(sizeof(checks) / sizeof(checks[0])));
        return fails ? 1 : 0;
    }
    pkg_diag("CLI002", "unknown registry subcommand '" + sub + "'",
             "run 'mz registry' to list the subcommands");
    return 1;
}

int cmd_pkg(int argc, char** argv) {
    if (argc < 1) {
        printf("usage: mz pkg <install|add|create|build|verify|inspect|info|list|publish|clean> [args]\n\n"
               "  mz pkg install <source>...   same as 'mz install' (binary MZX or source)\n"
               "  mz pkg add <name|publisher/name[@ver]>\n"
               "                               registry-aware install: official\n"
               "                               publisher first, alternatives only\n"
               "                               after an explicit choice\n"
               "  mz registry <show|status|refresh|verify>\n"
               "                               dynamic registry configuration\n"
               "  mz pkg create <name>         scaffold a new package (--layout external, --mzpkg)\n"
               "  mz pkg build <pkg> [--format source|mzx]\n"
               "                               validate / compile / wrap the package\n"
               "  mz pkg verify <pkg>          manifest + sources + dependencies check\n"
               "  mz pkg verify --full <pkg>   tera 16-check pipeline + reports\n"
               "  mz pkg publish <pkg>         verify + bundle + release + MZLib metadata\n"
               "  mz pkg inspect <pkg>         manifest, source, exports (no execution)\n"
               "  mz pkg info [name]           pkg.json registry (or one package's detail)\n"
               "  mz pkg list                  installed packages\n"
               "  mz pkg clean                 remove leftover staging directories\n");
        return 0;
    }
    string sub = argv[0];
    if (sub == "install" || sub == "i") return cmd_install(argc - 1, argv + 1);
    if (sub == "add") return cmd_pkg_add(argc - 1, argv + 1);
    if (sub == "create") return pkg_sub_create(argc - 1, argv + 1);
    if (sub == "build") return pkg_sub_build(argc - 1, argv + 1);
    if (sub == "verify") return pkg_sub_verify(argc - 1, argv + 1);
    if (sub == "publish") return pkg_sub_publish(argc - 1, argv + 1);
    if (sub == "inspect") return pkg_sub_inspect(argc - 1, argv + 1);
    if (sub == "info") return cmd_pkg_info(argc - 1, argv + 1);
    if (sub == "list") return cmd_pkg_list(argc - 1, argv + 1);
    if (sub == "clean") return pkg_sub_clean(argc - 1, argv + 1);
    pkg_diag("CLI002", "unknown pkg subcommand '" + sub + "'",
             "run 'mz pkg' to list the subcommands");
    return 1;
}

int cmd_cache(int argc, char** argv) {
    if (argc < 1) {
        printf("usage: mz cache <info|clean>\n");
        return 0;
    }
    string sub = argv[0];
    if (sub == "info") {
        unsigned long long total = 0;
        int entries = 0;
        DIR* d = opendir(git_cache_root().c_str());
        if (d) {
            struct dirent* e;
            while ((e = readdir(d)) != NULL) {
                if (e->d_name[0] == '.') continue;
                entries++;
                total += (unsigned long long)dir_tree_size(git_cache_root() + "/" + e->d_name);
            }
            closedir(d);
        }
        printf("git cache: %d entr(ies), %.1f MiB — %s\n", entries,
               (double)total / (1024.0 * 1024.0), git_cache_root().c_str());
        return 0;
    }
    if (sub == "clean") {
        int removed = 0;
        DIR* d = opendir(git_cache_root().c_str());
        if (d) {
            struct dirent* e;
            while ((e = readdir(d)) != NULL) {
                if (e->d_name[0] == '.') continue;
                if (remove_tree(git_cache_root() + "/" + e->d_name)) removed++;
            }
            closedir(d);
        }
        printf("cache clean: removed %d cache entr(ies) from %s\n", removed,
               git_cache_root().c_str());
        return 0;
    }
    pkg_diag("CLI002", "unknown cache subcommand '" + sub + "'",
             "run 'mz cache info' or 'mz cache clean'");
    return 1;
}
