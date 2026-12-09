/*
 * mz_pkgman.cpp — package manager CLI implementation (see mz_pkgman.h).
 *
 * Scope notes (honest boundaries of this build):
 *  - Source packages (Git repos, local directories, .tar.gz archives) are
 *    fully supported: install, update, uninstall, list, info, search,
 *    create, verify, inspect, build (source format).
 *  - Library MZX artifact encoding (--format mzx) is planned for a later
 *    3.14.0 alpha and reports a structured error instead of pretending.
 *  - The package source of truth is the manifest (mozhi.toml, legacy
 *    package.toml accepted); nothing from a package is ever executed.
 */
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "mz_pkgman.h"

#include "mz_diag.h"
#include "mz_errors.h"
#include "mz_version.h"
#include "lexer.h"
#include "parser.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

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

static bool valid_pkg_name(const string& n) {
    if (n.empty() || n.size() > 64) return false;
    for (char c : n) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) return false;
    }
    return n[0] != '-' && n[n.size() - 1] != '-';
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
    return p.size() > 3 && p.compare(p.size() - 3, 3, ".mz") == 0;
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
        } else if (section == "dependencies" || section.rfind("dependencies.", 0) == 0 ||
                   section == "build-dependencies") {
            if (key == "name" || key == "version") continue; /* junk guard */
            m.dependencies.push_back({key, value});
        }
    }

    if (!have_name || !valid_pkg_name(m.name)) {
        m.error = "manifest is missing a valid [package] name "
                  "(lowercase letters, digits, '-' and '_', 1-64 chars)";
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
                  "' must be a relative .mz path inside the package";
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
    m.ok = true;
    return m;
}

static Manifest load_manifest(const string& dir) {
    string text = read_file(dir + "/mozhi.toml");
    if (!text.empty()) return parse_manifest_text(text, dir + "/mozhi.toml");
    text = read_file(dir + "/package.toml"); /* legacy layout */
    if (!text.empty()) return parse_manifest_text(text, dir + "/package.toml");
    Manifest m;
    m.error = dir + ": no mozhi.toml manifest found (searched mozhi.toml and "
              "package.toml; a package needs a [package] section with name, "
              "version and entry — main accepted)";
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

    /* local path: contains '/', './', '~' or ends with a known archive ext */
    if (s.rfind("./", 0) == 0 || s.rfind("/", 0) == 0 ||
        s.rfind("../", 0) == 0 || s.rfind("~/", 0) == 0 ||
        (s.find(".tar.gz") == s.size() - 7 && s.size() > 7) ||
        (s.rfind(".tgz") == s.size() - 4 && s.size() > 4)) {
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

static bool extract_archive(const string& archive, string* err, string* tree_out) {
    if (archive.size() <= 7 ||
        (archive.compare(archive.size() - 7, 7, ".tar.gz") != 0 &&
         archive.compare(archive.size() - 4, 4, ".tgz") != 0)) {
        *err = "unsupported archive format (use a directory or a .tar.gz)";
        return false;
    }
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

static bool install_one(const string& raw_source, InstallCtx* ctx, string* err,
                        int* out_installed = NULL) {
    if (ctx->depth > 16) {
        pkg_diag("PKG004", "dependency chain exceeds 16 levels",
                 "flatten the dependency graph or install the leaf packages directly");
        *err = "dependency chain too deep";
        return false;
    }

    PkgSource src;
    string perr;
    if (!parse_source(raw_source, &src, &perr)) {
        pkg_diag("PKG001", perr,
                 "valid forms: github:<user>/<repo>[@tag|#ref], https://…git, "
                 "./local-dir, ./archive.tar.gz");
        *err = perr;
        return false;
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
            if (!extract_archive(src.local_path, err, &tree)) return false;
        } else {
            *err = "local package path does not exist: " + src.local_path;
            pkg_diag("PKG003", *err, "check the path and run from the right directory");
            return false;
        }
    } else {
        if (!fetch_to_cache(src, err, &tree, &commit)) return false;
    }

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
                   "  github:<user>/<repo>#main     branch\n"
                   "  github:<user>/<repo>#<sha>    commit\n"
                   "  https://host/user/repo.git    any HTTPS Git URL\n"
                   "  ./my-package                  local directory\n"
                   "  ./my-package.tar.gz           local archive\n\n"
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
                pkg_diag("PKG003", "package '" + n + "' is not installed", NULL);
                return 1;
            }
        }
    }
    int rc = 0;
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
        if (local.empty() && global.empty()) {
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
    if (argc < 1 || !argv[0][0]) {
        pkg_diag("CLI003", "'mz search' needs a query",
                 "example: mz search math");
        return 1;
    }
    string q = argv[0];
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
    printf("search the official registry online: mz list --available\n");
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
    if (argc < 1) {
        pkg_diag("CLI003", "'mz pkg create' needs a package name",
                 "example: mz pkg create mypackage");
        return 1;
    }
    string name = argv[0];
    if (!valid_pkg_name(name)) {
        pkg_diag("PKG002", "'" + name + "' is not a valid package name "
                 "(lowercase letters, digits, '-' and '_')", NULL);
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
    toml += "type = \"library\"\n\n";
    toml += "[dependencies]\n";
    if (!write_file_atomic(name + "/mozhi.toml", toml)) {
        pkg_diag("PKG001", "cannot write mozhi.toml", NULL);
        return 1;
    }
    string main_mz =
        "# " + name + " — public functions are importable by consumers.\n"
        "pub fn hello() {\n    return \"hello from " + name + "\"\n}\n\n"
        "pub fn add(a, b) {\n    return a + b\n}\n\n"
        "fn private_helper() {\n    return 42\n}\n";
    write_file_atomic(name + "/src/main.mz", main_mz);
    write_file_atomic(name + "/tests/" + name + ".test.mz",
        string("# run with: mozhi test\n") +
        "assert_eq(add(1, 2), 3, \"add works\")\n");
    write_file_atomic(name + "/.gitignore", string("build/\n"));
    printf("created %s/\n", name.c_str());
    printf("  mozhi.toml          manifest ([package] name/version/main/type)\n");
    printf("  src/main.mz         pub fn hello, pub fn add, private helper\n");
    printf("  tests/%s.test.mz\n", name.c_str());
    printf("next: mz pkg build %s   |   mz pkg verify %s\n", name.c_str(), name.c_str());
    return 0;
}

static int pkg_sub_build(int argc, char** argv) {
    string arg, format = "source";
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if (a == "--format" && i + 1 < argc) format = argv[++i];
        else if (a == "-f" && i + 1 < argc) format = argv[++i];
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
    if (format != "source") {
        pkg_diag("BLD001",
                 "--format " + format + " is not available in this build: library "
                 "MZX artifact encoding ships in a later 3.14.0 alpha",
                 "use --format source (validates the package and records its "
                 "exports) until the MZX library encoder lands");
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

static int pkg_sub_verify(int argc, char** argv) {
    if (argc < 1) {
        pkg_diag("CLI003", "'mz pkg verify' needs a package name or directory",
                 "example: mz pkg verify math");
        return 1;
    }
    string err;
    bool gs = false;
    string dir = resolve_pkg_dir_arg(argv[0], &err, &gs);
    if (dir.empty()) {
        pkg_diag("PKG003", err, NULL);
        return 1;
    }
    Manifest m = load_manifest(dir);
    if (!m.ok) {
        pkg_diag("PKG002", m.error, NULL);
        return 1;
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
        pkg_diag("CLI003", "'mz pkg inspect' needs a package name or directory",
                 "example: mz pkg inspect math   |   mz pkg inspect ./mypkg");
        return 1;
    }
    string arg = argv[0];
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

int cmd_pkg(int argc, char** argv) {
    if (argc < 1) {
        printf("usage: mz pkg <create|build|verify|inspect|info|list|clean> [args]\n\n"
               "  mz pkg create <name>         scaffold a new package\n"
               "  mz pkg build <pkg> [--format source]\n"
               "                               validate the package and record exports\n"
               "  mz pkg verify <pkg>          manifest + sources + dependencies check\n"
               "  mz pkg inspect <pkg>         manifest, source, exports\n"
               "  mz pkg info [name]           pkg.json registry (or one package's detail)\n"
               "  mz pkg list                  installed packages\n"
               "  mz pkg clean                 remove leftover staging directories\n");
        return 0;
    }
    string sub = argv[0];
    if (sub == "create") return pkg_sub_create(argc - 1, argv + 1);
    if (sub == "build") return pkg_sub_build(argc - 1, argv + 1);
    if (sub == "verify") return pkg_sub_verify(argc - 1, argv + 1);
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
