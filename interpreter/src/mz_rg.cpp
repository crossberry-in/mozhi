/* mz_rg.cpp — native multi-registry manager (`mz i rg`).
 *
 * Native port of the 3.16.1 npm launcher registry manager (npm/lib/rg.js)
 * so the install.sh-delivered interpreter binary supports the exact same
 * command surface, config format and error codes:
 *
 *   mz i rg | mz rg                       help + configured registries
 *   mz i rg add <spec> (mz add rg <spec>) register a registry
 *   mz i rg list / ls (mz rg list)        list configured registries
 *   mz i rg remove <name> [--force]       safe removal (RG4001)
 *   mz i rg update [name]                 refresh manifest caches
 *   mz i rg search <pkg>                  search across all registries
 *
 * Registries: github <user>/<repo> (manifest mozhi-registry.json at the
 * repo root or --path; --branch, --name), plain https:// URL, or a local
 * ./directory. Config persists in ~/.mozhi/registries.json (mode 0600)
 * in the npm launcher's schema so both CLIs share one configuration;
 * manifests are cached under ~/.mozhi/cache/registries/ and installs and
 * searches fall back to the cached copy offline (output annotated).
 *
 * Networking: curl via execvp (no shell), token passed through a 0600
 * header file so it never appears in argv or logs. Tokens resolve
 * $GITHUB_TOKEN -> $MOZHI_GH_TOKEN -> $GH_TOKEN -> $MOZHI_GITHUB_TOKEN
 * -> ~/.mozhi/auth.json and are attached only to GitHub raw/api
 * endpoints — never to user-configured URL registries.
 *
 * The `mz install <name>` integration lives in mz_pkgman.cpp
 * (install_one) and resolves bare names through the default registry
 * index first, then these added registries: registry-relative entries
 * install as single-file libs into ~/.mozhi/libs (ledger-tracked),
 * release-tag entries install through the standard package flow after
 * a checksum-verified <name>.mz.pkg.zip download (unpacked by mz_zip).
 */
#include "mz_rg.h"
#include "mz_diag.h"
#include "mz_errors.h"
#include "mz_version.h"

extern "C" {
#include "sha.h"
}

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

using std::string;
using std::vector;

/* ------------------------------------------------------------------ */
/* output mode (mirrors mz_pkgman's diagnostics flags)                 */
/* ------------------------------------------------------------------ */

static int s_json_mode = 0;
static int s_color_mode = -1;
static int s_verbose = 0;

extern "C" void mz_rg_set_output_mode(int json_mode, int color_mode, int verbose) {
    s_json_mode = json_mode;
    s_color_mode = color_mode;
    s_verbose = verbose;
}

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static string trim(const string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static bool file_exists(const string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

static bool dir_exists(const string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_dir(const string& p) { return dir_exists(p); }

static bool mkdirs(const string& path) {
    if (path.empty()) return false;
    string cur;
    size_t i = 0;
    if (path[0] == '/') { cur = "/"; i = 1; }
    while (i <= path.size()) {
        size_t next = path.find('/', i);
        if (next == string::npos) next = path.size();
        if (next > i) {
            cur += path.substr(i, next - i);
            if (!is_dir(cur) && mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) return false;
            cur += "/";
        }
        i = next + 1;
    }
    return is_dir(path);
}

static bool remove_tree(const string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return true;
    if (!S_ISDIR(st.st_mode)) return unlink(path.c_str()) == 0;
    DIR* d = opendir(path.c_str());
    bool ok = true;
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            ok = remove_tree(path + "/" + e->d_name) && ok;
        }
        closedir(d);
    }
    return rmdir(path.c_str()) == 0 && ok;
}

static string read_file(const string& path, size_t max_bytes = 8 * 1024 * 1024) {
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

/* atomic write with an explicit mode (0600 for config, 0644 default) */
static bool write_file_mode(const string& path, const string& content, mode_t mode) {
    string tmp = path + ".tmp-" + std::to_string((long)getpid());
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    size_t w = content.empty() ? 0 : fwrite(content.data(), 1, content.size(), f);
    fclose(f);
    if (w != content.size()) { unlink(tmp.c_str()); return false; }
    chmod(tmp.c_str(), mode);
    if (rename(tmp.c_str(), path.c_str()) != 0) { unlink(tmp.c_str()); return false; }
    return true;
}

static string now_iso() {
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    char buf[40];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    return buf;
}

/* JSON string escape for config/ledger serialization */
static string json_escape(const string& s) {
    string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += (char)c;
                }
        }
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* child process plumbing (execvp only — never a shell)                */
/* ------------------------------------------------------------------ */

static void devnull_stderr_child(void) {
    int fd = open("/dev/null", O_WRONLY);
    if (fd >= 0) { dup2(fd, 2); if (fd != 2) close(fd); }
}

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

/* ------------------------------------------------------------------ */
/* diagnostics (same engine as the package manager)                    */
/* ------------------------------------------------------------------ */

static void rg_diag(const char* code, const string& reason, const char* help) {
    MZDiagnostics d;
    mz_diag_init(&d);
    mz_diag_set_source(&d, NULL, "<cli>");
    mz_diag_set_output_mode(&d, s_json_mode, s_color_mode, s_verbose);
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

static string registries_file() { return mozhi_home() + "/registries.json"; }
static string auth_file() { return mozhi_home() + "/auth.json"; }
static string cache_dir() { return mozhi_home() + "/cache/registries"; }
static string libs_root(bool global_scope) {
    return global_scope ? mozhi_home() + "/libs" : ".mozhi/libs";
}
static string default_registry_cache() { return mozhi_home() + "/registry/registry.json"; }

static string raw_base() {
    const char* e = getenv("MOZHI_GH_RAW");
    string b = (e && e[0]) ? string(e) : "https://raw.githubusercontent.com";
    while (b.size() && b[b.size() - 1] == '/') b.pop_back();
    return b;
}

static string api_base() {
    const char* e = getenv("MOZHI_GH_API");
    string b = (e && e[0]) ? string(e) : "https://api.github.com";
    while (b.size() && b[b.size() - 1] == '/') b.pop_back();
    return b;
}

static string default_registry_url() {
    const char* e = getenv("MOZHI_REGISTRY_URL");
    return (e && e[0]) ? string(e)
                       : "https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/mozhi-registry.json";
}

/* ------------------------------------------------------------------ */
/* JSON parser (self-contained; depth-capped)                          */
/* ------------------------------------------------------------------ */

struct JVal {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } t = NUL;
    bool b = false;
    double num = 0;
    string str;
    vector<JVal> arr;
    vector<std::pair<string, JVal>> obj;

    const JVal* get(const string& key) const {
        for (auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return NULL;
    }
};

struct JParser {
    const char* p;
    const char* end;
    string err;
    int depth = 0;

    JParser(const string& text) : p(text.c_str()), end(text.c_str() + text.size()) {}

    void skip_ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    }

    bool peek(char c) { skip_ws(); return p < end && *p == c; }

    bool parse(JVal* out) {
        skip_ws();
        if (!parse_value(out)) return false;
        skip_ws();
        if (p != end) { err = "trailing data after JSON value"; return false; }
        return true;
    }

    bool parse_value(JVal* v) {
        if (++depth > 32) { err = "JSON nesting too deep"; return false; }
        bool ok = parse_value_inner(v);
        depth--;
        return ok;
    }

    bool parse_value_inner(JVal* v) {
        skip_ws();
        if (p >= end) { err = "unexpected end of JSON"; return false; }
        char c = *p;
        if (c == '{') return parse_obj(v);
        if (c == '[') return parse_arr(v);
        if (c == '"') { v->t = JVal::STR; return parse_string(&v->str); }
        if (c == 't') return parse_lit(v, "true", JVal::BOOL, true);
        if (c == 'f') return parse_lit(v, "false", JVal::BOOL, false);
        if (c == 'n') return parse_lit(v, "null", JVal::NUL, false);
        return parse_number(v);
    }

    bool parse_lit(JVal* v, const char* lit, JVal::Type t, bool b) {
        size_t n = strlen(lit);
        if ((size_t)(end - p) < n || strncmp(p, lit, n) != 0) {
            err = string("invalid JSON literal (expected ") + lit + ")";
            return false;
        }
        p += n;
        v->t = t;
        v->b = b;
        return true;
    }

    bool parse_number(JVal* v) {
        const char* start = p;
        if (p < end && *p == '-') p++;
        while (p < end && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' ||
                           *p == '+' || *p == '-')) {
            p++;
        }
        if (p == start) { err = "invalid JSON value"; return false; }
        v->t = JVal::NUM;
        v->num = strtod(start, NULL);
        return true;
    }

    bool parse_string(string* out) {
        skip_ws(); /* tolerant entry: keys/values may follow whitespace */
        if (p >= end || *p != '"') { err = "expected JSON string"; return false; }
        p++;
        out->clear();
        while (p < end) {
            unsigned char c = (unsigned char)*p;
            if (c == '"') { p++; return true; }
            if (c == '\\') {
                p++;
                if (p >= end) { err = "unterminated escape in JSON string"; return false; }
                char e = *p++;
                switch (e) {
                    case '"': out->push_back('"'); break;
                    case '\\': out->push_back('\\'); break;
                    case '/': out->push_back('/'); break;
                    case 'b': out->push_back('\b'); break;
                    case 'f': out->push_back('\f'); break;
                    case 'n': out->push_back('\n'); break;
                    case 'r': out->push_back('\r'); break;
                    case 't': out->push_back('\t'); break;
                    case 'u': {
                        unsigned int cp = 0;
                        if (!read_hex4(&cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 6 &&
                            p[0] == '\\' && p[1] == 'u') {
                            /* surrogate pair */
                            const char* save = p;
                            p += 2;
                            unsigned int lo = 0;
                            if (!read_hex4(&lo)) { p = save; }
                            else if (lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else {
                                p = save;
                            }
                        }
                        /* UTF-8 encode */
                        if (cp < 0x80) {
                            out->push_back((char)cp);
                        } else if (cp < 0x800) {
                            out->push_back((char)(0xC0 | (cp >> 6)));
                            out->push_back((char)(0x80 | (cp & 0x3F)));
                        } else if (cp < 0x10000) {
                            out->push_back((char)(0xE0 | (cp >> 12)));
                            out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out->push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out->push_back((char)(0xF0 | (cp >> 18)));
                            out->push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                            out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out->push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        err = "invalid escape in JSON string";
                        return false;
                }
                continue;
            }
            out->push_back((char)c);
            p++;
        }
        err = "unterminated JSON string";
        return false;
    }

    bool read_hex4(unsigned int* out) {
        if (end - p < 4) { err = "truncated \\u escape"; return false; }
        unsigned int v = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else { err = "invalid \\u escape"; return false; }
        }
        *out = v;
        return true;
    }

    bool parse_arr(JVal* v) {
        v->t = JVal::ARR;
        p++; /* [ */
        skip_ws();
        if (p < end && *p == ']') { p++; return true; }
        while (true) {
            v->arr.emplace_back();
            if (!parse_value(&v->arr.back())) return false;
            skip_ws();
            if (p < end && *p == ',') { p++; continue; }
            if (p < end && *p == ']') { p++; return true; }
            err = "expected ',' or ']' in JSON array";
            return false;
        }
    }

    bool parse_obj(JVal* v) {
        v->t = JVal::OBJ;
        p++; /* { */
        skip_ws();
        if (p < end && *p == '}') { p++; return true; }
        while (true) {
            string key;
            if (!parse_string(&key)) return false;
            skip_ws();
            if (p >= end || *p != ':') { err = "expected ':' in JSON object"; return false; }
            p++;
            v->obj.emplace_back();
            v->obj.back().first = key;
            if (!parse_value(&v->obj.back().second)) return false;
            skip_ws();
            if (p < end && *p == ',') { p++; continue; }
            if (p < end && *p == '}') { p++; return true; }
            err = "expected ',' or '}' in JSON object";
            return false;
        }
    }
};

/* ------------------------------------------------------------------ */
/* registry config (~/.mozhi/registries.json, 0600)                    */
/* ------------------------------------------------------------------ */

struct RgRegistry {
    string name;
    string kind;    /* "github" | "url" | "local" */
    string repo;    /* github */
    string branch;  /* github (default main) */
    string url;     /* url */
    string dir;     /* local */
    string subpath; /* optional, all kinds */
    bool priv = false;
    string added;
};

static const char* RG_NAME_CHARS =
    "^[A-Za-z_][A-Za-z0-9_-]*$"; /* shown in hints, npm parity */

static bool rg_name_ok(const string& n) {
    if (n.empty() || n.size() > 64) return false;
    if (!((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= 'a' && n[0] <= 'z') || n[0] == '_')) return false;
    for (char c : n) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

extern "C" int mz_rg_name_like(const char* word) {
    if (!word) return 0;
    return rg_name_ok(word) ? 1 : 0;
}

static bool load_config(vector<RgRegistry>* out) {
    out->clear();
    string text = read_file(registries_file(), 1024 * 1024);
    if (text.empty()) return true; /* no config yet */
    JVal root;
    JParser jp(text);
    if (!jp.parse(&root) || root.t != JVal::OBJ) return true;
    const JVal* regs = root.get("registries");
    if (!regs || regs->t != JVal::ARR) return true;
    for (auto& r : regs->arr) {
        if (r.t != JVal::OBJ) continue;
        RgRegistry cfg;
        const JVal* v;
        if ((v = r.get("name")) && v->t == JVal::STR) cfg.name = v->str;
        if ((v = r.get("kind")) && v->t == JVal::STR) cfg.kind = v->str;
        if ((v = r.get("repo")) && v->t == JVal::STR) cfg.repo = v->str;
        if ((v = r.get("branch")) && v->t == JVal::STR) cfg.branch = v->str;
        if ((v = r.get("url")) && v->t == JVal::STR) cfg.url = v->str;
        if ((v = r.get("dir")) && v->t == JVal::STR) cfg.dir = v->str;
        if ((v = r.get("subpath")) && v->t == JVal::STR) cfg.subpath = v->str;
        if ((v = r.get("private")) && v->t == JVal::BOOL) cfg.priv = v->b;
        if ((v = r.get("added")) && v->t == JVal::STR) cfg.added = v->str;
        if (!cfg.name.empty()) out->push_back(cfg);
    }
    return true;
}

static bool save_config(const vector<RgRegistry>& regs) {
    string json = "{\n  \"version\": 1,\n  \"registries\": [\n";
    for (size_t i = 0; i < regs.size(); i++) {
        const RgRegistry& r = regs[i];
        json += "    {\n";
        json += "      \"name\": \"" + json_escape(r.name) + "\",\n";
        json += "      \"kind\": \"" + json_escape(r.kind) + "\"";
        if (r.kind == "github") {
            json += ",\n      \"repo\": \"" + json_escape(r.repo) + "\"";
            json += ",\n      \"branch\": \"" + json_escape(r.branch.empty() ? "main" : r.branch) + "\"";
        }
        if (r.kind == "url") json += ",\n      \"url\": \"" + json_escape(r.url) + "\"";
        if (r.kind == "local") json += ",\n      \"dir\": \"" + json_escape(r.dir) + "\"";
        if (!r.subpath.empty()) {
            json += ",\n      \"subpath\": \"" + json_escape(r.subpath) + "\"";
        }
        if (r.priv) json += ",\n      \"private\": true";
        json += ",\n      \"added\": \"" + json_escape(r.added.empty() ? now_iso() : r.added) + "\"";
        json += "\n    }";
        if (i + 1 < regs.size()) json += ",";
        json += "\n";
    }
    json += "  ]\n}\n";
    mkdirs(mozhi_home());
    return write_file_mode(registries_file(), json, 0600);
}

/* ------------------------------------------------------------------ */
/* token handling (never stored in any repo, never printed)            */
/* ------------------------------------------------------------------ */

struct RgAuth {
    string token;
    string source;
    bool ok() const { return !token.empty(); }
};

static RgAuth github_token() {
    static const char* ENVS[] = {"GITHUB_TOKEN", "MOZHI_GH_TOKEN", "GH_TOKEN", "MOZHI_GITHUB_TOKEN"};
    for (const char* name : ENVS) {
        const char* v = getenv(name);
        if (v && v[0]) return RgAuth{string(v), "env"};
    }
    string text = read_file(auth_file(), 64 * 1024);
    if (!text.empty()) {
        JVal root;
        JParser jp(text);
        if (jp.parse(&root) && root.t == JVal::OBJ) {
            const JVal* gh = root.get("github");
            if (gh && gh->t == JVal::STR && !gh->str.empty()) {
                struct stat st;
                if (stat(auth_file().c_str(), &st) == 0 && (st.st_mode & 077)) {
                    fprintf(stderr, "mz: warning: %s is readable by group/others — run: chmod 600 %s\n",
                            auth_file().c_str(), auth_file().c_str());
                }
                return RgAuth{gh->str, "auth.json"};
            }
        }
    }
    return RgAuth{};
}

/* Authorization is attached ONLY to GitHub raw/api endpoints — never to
 * user-configured arbitrary URL registries. */
static bool url_is_github_hosted(const string& url) {
    string rb = raw_base();
    string ab = api_base();
    return (url.rfind(rb + "/", 0) == 0) || (url.rfind(ab + "/", 0) == 0);
}

/* ------------------------------------------------------------------ */
/* curl plumbing (execvp, no shell; token via 0600 header file)        */
/* ------------------------------------------------------------------ */

static const unsigned long long RG_MANIFEST_CAP = 16ull * 1024 * 1024;
static const unsigned long long RG_ASSET_CAP = 64ull * 1024 * 1024;

/* Fetch url to dest. Returns true on HTTP 2xx. http_code_out carries the
 * final status (0 = network failure). */
static bool rg_curl(const string& url, const string& dest, int max_time,
                    unsigned long long max_bytes, const char* accept,
                    int* http_code_out, string* net_err) {
    vector<string> args;
    args.push_back("curl");
    args.push_back("-sSL");
    args.push_back("--max-time");
    args.push_back(std::to_string(max_time));
    args.push_back("--max-filesize");
    args.push_back(std::to_string(max_bytes));
    args.push_back("--write-out");
    args.push_back("%{http_code}");
    RgAuth auth;
    if (url_is_github_hosted(url)) {
        auth = github_token();
        if (auth.ok()) {
            string hdr_path = mozhi_home() + "/cache/.auth-" + std::to_string((long)getpid());
            mkdirs(mozhi_home() + "/cache");
            FILE* hf = fopen(hdr_path.c_str(), "w");
            if (hf) {
                chmod(hdr_path.c_str(), 0600);
                fprintf(hf, "Authorization: Bearer %s\n", auth.token.c_str());
                fclose(hf);
                args.push_back("--header");
                args.push_back("@" + hdr_path);
                args.push_back("--header");
                args.push_back("x-mz-auth-source: " + auth.source); /* diagnostics only */
            }
        }
    }
    if (accept && accept[0]) {
        args.push_back("--header");
        args.push_back(string("Accept: ") + accept);
    }
    args.push_back("-o");
    args.push_back(dest);
    args.push_back(url);
    int rc = 0;
    string code = run_capture(args, &rc);
    /* remove the auth header file immediately (best effort) */
    string hdr_glob = mozhi_home() + "/cache/.auth-" + std::to_string((long)getpid());
    unlink(hdr_glob.c_str());
    int http_code = 0;
    if (code.size() == 3) {
        bool digits = true;
        for (char c : code) if (c < '0' || c > '9') { digits = false; break; }
        if (digits) http_code = atoi(code.c_str());
    }
    if (http_code_out) *http_code_out = http_code;
    if (rc != 0 && http_code == 0) {
        if (net_err) {
            *net_err = rc == 28 ? "timed out" : (rc == 63 ? "exceeded size budget" : "network error");
        }
        return false;
    }
    return http_code >= 200 && http_code < 300 && file_exists(dest);
}

static bool fetch_to_string(const string& url, int max_time, unsigned long long cap,
                            const char* accept, string* text, int* http_code, string* net_err) {
    string tmp = mozhi_home() + "/cache/.rg-fetch-" + std::to_string((long)getpid()) + "-" +
                 std::to_string((unsigned long)time(NULL));
    mkdirs(mozhi_home() + "/cache");
    unlink(tmp.c_str());
    bool ok = rg_curl(url, tmp, max_time, cap, accept, http_code, net_err);
    if (ok) *text = read_file(tmp, cap);
    unlink(tmp.c_str());
    return ok;
}

/* ------------------------------------------------------------------ */
/* manifest model + validation                                         */
/* ------------------------------------------------------------------ */

struct RgPkg {
    string name;
    string version;
    string description;
    string category;
    string repo;      /* release-tag style */
    string tag;
    string source;    /* registry-relative style */
    string install;   /* alternative to source */
    string import_as;
    string rel_tag;   /* resolved tag when using a versions map */
    string rel_sha;   /* pinned checksum when the manifest provides one */
    vector<string> keywords;
    bool has_versions = false;
    vector<std::pair<string, JVal>> versions; /* raw per-version objects */
};

static bool name_re_ok(const string& n) { return rg_name_ok(n); }

static int semver_cmp(const string& a, const string& b) {
    /* numeric per-dot compare with suffix tiebreak ("1.0.0-rc1" < "1.0.0") */
    size_t i = 0, j = 0;
    while (true) {
        long long na = 0, nb = 0;
        bool da = false, db = false;
        while (i < a.size() && a[i] >= '0' && a[i] <= '9') { na = na * 10 + (a[i] - '0'); i++; da = true; }
        while (j < b.size() && b[j] >= '0' && b[j] <= '9') { nb = nb * 10 + (b[j] - '0'); j++; db = true; }
        if (da && db && na != nb) return na < nb ? -1 : 1;
        bool ea = i >= a.size() || a[i] == '-' || a[i] == '+';
        bool eb = j >= b.size() || b[j] == '-' || b[j] == '+';
        if (ea && eb) break;
        if (ea) return -1;
        if (eb) return 1;
        i++;
        j++;
    }
    string sa = a, sb = b;
    return sa < sb ? -1 : (sa > sb ? 1 : 0);
}

/* Validate a registry manifest (npm parity: RG2002/RG2003 rules). */
static bool validate_manifest(const string& text, const string& source,
                              vector<RgPkg>* pkgs, string* regname, string* err, int* rgcode) {
    *rgcode = 0;
    JVal root;
    {
        JParser jp(text);
        if (!jp.parse(&root)) {
            string why = jp.err.substr(0, 120);
            *err = "registry manifest is not valid JSON: " + source + " (" + why + ")";
            *rgcode = 2002;
            return false;
        }
    }
    const JVal* packages = NULL;
    if (root.t == JVal::ARR) {
        packages = &root;
    } else if (root.t == JVal::OBJ) {
        packages = root.get("packages");
        const JVal* rn = root.get("registry");
        if (rn && rn->t == JVal::STR && regname) *regname = rn->str;
    }
    if (!packages || packages->t != JVal::ARR) {
        *err = "registry manifest has no \"packages\" array: " + source;
        *rgcode = 2003;
        return false;
    }
    if (packages->arr.size() > 10000) {
        *err = "registry manifest exceeds 10000 entries: " + source;
        *rgcode = 2003;
        return false;
    }
    vector<std::pair<string, string>> seen;
    for (size_t i = 0; i < packages->arr.size(); i++) {
        const JVal& p = packages->arr[i];
        string where = source + " packages[" + std::to_string(i) + "]";
        if (p.t != JVal::OBJ) {
            *err = where + " is not an object";
            *rgcode = 2003;
            return false;
        }
        RgPkg e;
        const JVal* v;
        if ((v = p.get("name")) && v->t == JVal::STR) e.name = v->str;
        if (!name_re_ok(e.name)) {
            string shown = e.name.substr(0, 40);
            *err = where + " (\"" + shown + "\") has an invalid or missing \"name\"";
            *rgcode = 2003;
            return false;
        }
        if ((v = p.get("description")) && v->t == JVal::STR) e.description = v->str;
        if ((v = p.get("category")) && v->t == JVal::STR) e.category = v->str;
        if ((v = p.get("repo")) && v->t == JVal::STR) e.repo = v->str;
        if ((v = p.get("tag")) && v->t == JVal::STR) e.tag = v->str;
        if ((v = p.get("source")) && v->t == JVal::STR) e.source = v->str;
        if ((v = p.get("install")) && v->t == JVal::STR) e.install = v->str;
        if ((v = p.get("import_as")) && v->t == JVal::STR) e.import_as = v->str;
        if ((v = p.get("version")) && v->t == JVal::STR) e.version = v->str;
        const JVal* vers = p.get("versions");
        if (vers && vers->t == JVal::OBJ) {
            if (vers->obj.empty()) {
                *err = where + " (\"" + e.name + "\") has an empty or invalid \"versions\" map";
                *rgcode = 2003;
                return false;
            }
            e.has_versions = true;
            e.versions = vers->obj;
        }
        if (!e.has_versions && e.version.empty()) {
            *err = where + " (\"" + e.name + "\") has no \"version\"";
            *rgcode = 2003;
            return false;
        }
        if (e.repo.empty() && e.source.empty() && e.install.empty() && !e.has_versions) {
            *err = where + " (\"" + e.name + "\") has no distribution info";
            *rgcode = 2003;
            return false;
        }
        const JVal* kw = p.get("keywords");
        if (kw && kw->t != JVal::ARR) {
            *err = where + " (\"" + e.name + "\") \"keywords\" must be an array";
            *rgcode = 2003;
            return false;
        }
        if (kw) {
            for (auto& k : kw->arr) {
                if (k.t == JVal::STR) e.keywords.push_back(k.str);
            }
        }
        for (auto& s : seen) {
            if (s.first == e.name) {
                *err = where + " duplicates package name \"" + e.name +
                       "\" (first seen at " + s.second + ")";
                *rgcode = 2003;
                return false;
            }
        }
        seen.push_back({e.name, where});
        pkgs->push_back(e);
    }
    return true;
}

/* resolve a versions-map entry to (best version, tag, checksum) */
static void resolve_versions_entry(RgPkg* e) {
    if (!e->has_versions || e->versions.empty()) return;
    const string* best = NULL;
    for (auto& kv : e->versions) {
        if (!best || semver_cmp(kv.first, *best) > 0) best = &kv.first;
    }
    if (!best) return;
    for (auto& kv : e->versions) {
        if (kv.first == *best) {
            e->version = kv.first;
            const JVal* tag = kv.second.get("tag");
            if (tag && tag->t == JVal::STR) e->rel_tag = tag->str;
            const JVal* sha = kv.second.get("sha256");
            if (sha && sha->t == JVal::STR) e->rel_sha = sha->str;
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* per-registry manifest cache                                         */
/* ------------------------------------------------------------------ */

static string safe_name(const string& n) {
    string out;
    for (char c : n) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '.' || c == '-') {
            out.push_back(c);
        } else {
            out.push_back('_');
        }
    }
    return out;
}

static void write_cache(const string& name, const string& text, const string& source) {
    mkdirs(cache_dir());
    string base = cache_dir() + "/" + safe_name(name);
    write_file_mode(base + ".json", text, 0644);
    string meta = "{\n  \"fetchedAt\": \"" + now_iso() +
                  "\",\n  \"source\": \"" + json_escape(source) + "\"\n}\n";
    write_file_mode(base + ".meta.json", meta, 0644);
}

struct RgCache {
    string text;
    string fetched_at;
    string path;
};

static bool read_cache(const string& name, RgCache* out) {
    string base = cache_dir() + "/" + safe_name(name);
    out->path = base + ".json";
    out->text = read_file(out->path, RG_MANIFEST_CAP);
    if (out->text.empty()) return false;
    string meta = read_file(base + ".meta.json", 64 * 1024);
    if (!meta.empty()) {
        JVal m;
        JParser jp(meta);
        if (jp.parse(&m) && m.t == JVal::OBJ) {
            const JVal* fa = m.get("fetchedAt");
            if (fa && fa->t == JVal::STR) out->fetched_at = fa->str;
        }
    }
    return true;
}

static void clear_cache(const string& name) {
    string base = cache_dir() + "/" + safe_name(name);
    unlink((base + ".json").c_str());
    unlink((base + ".meta.json").c_str());
}

/* ------------------------------------------------------------------ */
/* manifest fetching + validation per registry kind                    */
/* ------------------------------------------------------------------ */

static bool fetch_repo_file(const string& repo, const string& branch, const string& rel,
                            int timeout_ms, string* text, string* source, string* err,
                            int* rgcode) {
    string clean = rel;
    while (clean.size() && clean[0] == '/') clean.erase(clean.begin());
    while (clean.size() && clean[clean.size() - 1] == '/') clean.pop_back();

    string raw_url = raw_base() + "/" + repo + "/" + branch + "/" + clean;
    int http_code = 0;
    string net_err;
    if (fetch_to_string(raw_url, timeout_ms / 1000, RG_MANIFEST_CAP, NULL, text, &http_code,
                        &net_err)) {
        *source = raw_url;
        return true;
    }
    if (http_code == 0) {
        *err = "network error fetching " + repo + " (" + net_err + ")";
        *rgcode = 2001;
        return false;
    }

    /* raw failed — try the API contents endpoint (works for private repos
     * with a token, and for hosts where raw is unavailable) */
    string api_url = api_base() + "/repos/" + repo + "/contents/" + clean + "?ref=" + branch;
    http_code = 0;
    net_err.clear();
    if (fetch_to_string(api_url, timeout_ms / 1000, RG_MANIFEST_CAP, "application/vnd.github.raw",
                        text, &http_code, &net_err)) {
        *source = api_url;
        return true;
    }
    if (http_code == 0) {
        *err = "network error fetching " + repo + " (" + net_err + ")";
        *rgcode = 2001;
        return false;
    }
    RgAuth auth = github_token();
    if (http_code == 401 || http_code == 403 || (!auth.ok() && http_code == 404)) {
        *err = "registry \"" + repo + "\" is not accessible (HTTP " + std::to_string(http_code) +
               (auth.ok() ? " with token" : "") + ")";
        *rgcode = 3001;
        return false;
    }
    *err = "no file " + clean + " in " + repo + " (branch " + branch + "; HTTP " +
           std::to_string(http_code) + ")";
    *rgcode = 2004;
    return false;
}

static bool read_local_file(const string& dir, const string& subpath, const string& rel,
                            string* text, string* source, string* err, int* rgcode) {
    string base = dir;
    if (!subpath.empty()) base += "/" + subpath;
    string target = base + "/" + rel;
    /* containment: the resolved target must stay under base */
    if (target.substr(0, base.size()) != base ||
        (target.size() > base.size() && target[base.size()] != '/')) {
        *err = "registry-relative source escapes the registry directory: " + rel;
        *rgcode = 2003;
        return false;
    }
    if (target.find("..") != string::npos) {
        *err = "registry-relative source escapes the registry directory: " + rel;
        *rgcode = 2003;
        return false;
    }
    if (!file_exists(target)) {
        *err = "no file at " + target;
        *rgcode = 2004;
        return false;
    }
    *text = read_file(target, RG_MANIFEST_CAP);
    *source = target;
    return true;
}

static bool fetch_url_manifest(const string& url, int timeout_ms, string* text, string* source,
                               string* err, int* rgcode) {
    string base = url;
    while (base.size() && base[base.size() - 1] == '/') base.pop_back();
    static const char* NAMES[] = {"mozhi-registry.json", "registry.json"};
    int http_code = 0;
    for (const char* n : NAMES) {
        string u = base + "/" + n;
        string net_err;
        http_code = 0;
        if (fetch_to_string(u, timeout_ms / 1000, RG_MANIFEST_CAP, NULL, text, &http_code,
                            &net_err)) {
            *source = u;
            return true;
        }
        if (http_code == 0) {
            *err = "network error fetching " + u + " (" + net_err + ")";
            *rgcode = 2001;
            return false;
        }
        if (http_code != 404) {
            *err = "registry fetch failed (HTTP " + std::to_string(http_code) + "): " + u;
            *rgcode = 2001;
            return false;
        }
    }
    *err = "no registry manifest at " + base;
    *rgcode = 2004;
    return false;
}

struct RgLoaded {
    vector<RgPkg> packages;
    string regname;
    string source;
    bool from_cache = false;
    string warn;
    int rgcode = 0;
    string err;
};

static const char* MANIFEST_NAMES[] = {"mozhi-registry.json", "registry.json"};

/* Load + validate one configured registry. refresh=true → network only
 * (rg update); refresh=false → network first, cached copy as fallback
 * (offline installs and searches). */
static bool load_registry(const RgRegistry& cfg, bool refresh, int timeout_ms, RgLoaded* out) {
    string text, source, err;
    int rgcode = 0;
    bool ok = false;

    if (cfg.kind == "github") {
        string prefix = cfg.subpath.empty() ? "" : cfg.subpath + "/";
        ok = fetch_repo_file(cfg.repo, cfg.branch.empty() ? "main" : cfg.branch,
                             prefix + MANIFEST_NAMES[0], timeout_ms, &text, &source, &err,
                             &rgcode);
        if (!ok && rgcode == 2004) {
            /* try the alternate manifest name before giving up */
            rgcode = 0;
            err.clear();
            ok = fetch_repo_file(cfg.repo, cfg.branch.empty() ? "main" : cfg.branch,
                                 prefix + MANIFEST_NAMES[1], timeout_ms, &text, &source, &err,
                                 &rgcode);
        }
    } else if (cfg.kind == "local") {
        for (int i = 0; i < 2 && !ok; i++) {
            rgcode = 0;
            err.clear();
            ok = read_local_file(cfg.dir, cfg.subpath, MANIFEST_NAMES[i], &text, &source, &err,
                                 &rgcode);
        }
    } else if (cfg.kind == "url") {
        ok = fetch_url_manifest(cfg.url, timeout_ms, &text, &source, &err, &rgcode);
    } else {
        err = "registry \"" + cfg.name + "\" has unknown kind: " + cfg.kind;
        rgcode = 1001;
    }

    if (ok) {
        string verr;
        int vcode = 0;
        if (!validate_manifest(text, source, &out->packages, &out->regname, &verr, &vcode)) {
            out->err = verr;
            out->rgcode = vcode;
            return false;
        }
        write_cache(cfg.name, text, source);
        out->source = source;
        out->from_cache = false;
        return true;
    }

    if (refresh) {
        out->err = err;
        out->rgcode = rgcode;
        return false;
    }

    /* fall back to the cached copy so installs and searches work offline */
    RgCache cached;
    if (read_cache(cfg.name, &cached)) {
        string verr;
        int vcode = 0;
        vector<RgPkg> pkgs;
        string rn;
        if (validate_manifest(cached.text, "cache: " + cached.path, &pkgs, &rn, &verr, &vcode)) {
            out->packages = pkgs;
            out->regname = rn;
            out->source = cached.path;
            out->from_cache = true;
            out->warn = cfg.name + ": using cached metadata from " + cached.path +
                        (cached.fetched_at.empty() ? "" : " (fetched " + cached.fetched_at + ")");
            return true;
        }
        /* cache corrupt — report the original error */
    }
    out->err = err;
    out->rgcode = rgcode;
    return false;
}

/* ------------------------------------------------------------------ */
/* default registry index (mozhi-doc)                                  */
/* ------------------------------------------------------------------ */

/* Fetch (or load from cache) the default registry index. Used by resolve
 * and by `rg update` / `rg search`. Returns false with err set when
 * neither network nor cache is available. */
static bool load_default_registry(bool refresh, vector<RgPkg>* pkgs, string* source,
                                 bool* from_cache, string* err, int* rgcode) {
    string url = default_registry_url();
    string text;
    if (url.rfind("file://", 0) == 0) {
        /* local default registry (air-gapped setups, tests) */
        text = read_file(url.substr(7), RG_MANIFEST_CAP);
        if (text.empty()) {
            *err = "cannot read the default registry file: " + url;
            *rgcode = 2004;
            return false;
        }
        string verr;
        int vcode = 0;
        string rn;
        if (!validate_manifest(text, url, pkgs, &rn, &verr, &vcode)) {
            *err = verr;
            *rgcode = vcode;
            return false;
        }
        *source = url;
        *from_cache = false;
        return true;
    }
    int http_code = 0;
    string net_err;
    if (fetch_to_string(url, 10, RG_MANIFEST_CAP, NULL, &text, &http_code, &net_err) &&
        !text.empty()) {
        string verr;
        int vcode = 0;
        string rn;
        if (!validate_manifest(text, url, pkgs, &rn, &verr, &vcode)) {
            *err = verr;
            *rgcode = vcode;
            return false;
        }
        string old = read_file(default_registry_cache(), RG_MANIFEST_CAP);
        if (old != text) write_file_mode(default_registry_cache(), text, 0644);
        *source = url;
        *from_cache = false;
        return true;
    }
    string cached = read_file(default_registry_cache(), RG_MANIFEST_CAP);
    if (!cached.empty()) {
        string verr;
        int vcode = 0;
        string rn;
        if (validate_manifest(cached, "cache: " + default_registry_cache(), pkgs, &rn, &verr,
                              &vcode)) {
            *source = "cache: " + default_registry_cache();
            *from_cache = true;
            return true;
        }
    }
    if (http_code == 0) {
        *err = "network error fetching the default registry (" + net_err + ")";
        *rgcode = 2001;
    } else {
        *err = "default registry unreachable (HTTP " + std::to_string(http_code) + "): " + url;
        *rgcode = 2004;
    }
    return false;
}

static const RgPkg* find_package(const vector<RgPkg>& pkgs, const string& name) {
    for (auto& p : pkgs) {
        if (p.name == name) return &p;
    }
    return NULL;
}

static bool search_match(const RgPkg& p, const string& q) {
    if (q.empty()) return true;
    string hay = p.name + " " + p.description + " " + p.category;
    for (auto& k : p.keywords) hay += " " + k;
    for (auto& c : hay) c = (char)tolower((unsigned char)c);
    return hay.find(q) != string::npos;
}

/* ------------------------------------------------------------------ */
/* registry source labels + in-use detection (RG4001)                  */
/* ------------------------------------------------------------------ */

static string registry_source_label(const RgRegistry& cfg) {
    if (cfg.kind == "github") {
        return cfg.repo + "@" + (cfg.branch.empty() ? "main" : cfg.branch) +
               (cfg.subpath.empty() ? "" : "/" + cfg.subpath);
    }
    if (cfg.kind == "url") return cfg.url;
    return cfg.dir;
}

/* Installed packages that came from a given registry: pkg.json records
 * whose repo/source references the registry's GitHub repo, plus the
 * libs-ledger entries recorded for that registry. */
static void registry_installed_users(const RgRegistry& cfg, vector<string>* users) {
    vector<string> record_files;
    record_files.push_back(mozhi_home() + "/pkg.json");
    record_files.push_back("./pkg.json");
    for (auto& rf : record_files) {
        string text = read_file(rf, 4 * 1024 * 1024);
        if (text.empty()) continue;
        JVal root;
        JParser jp(text);
        if (!jp.parse(&root) || root.t != JVal::OBJ) continue;
        const JVal* pkgs = root.get("packages");
        if (!pkgs || pkgs->t != JVal::ARR) continue;
        for (auto& p : pkgs->arr) {
            if (p.t != JVal::OBJ) continue;
            const JVal* n = p.get("name");
            const JVal* repo = p.get("repo");
            const JVal* src = p.get("source");
            bool hit = false;
            if (cfg.kind == "github" && repo && repo->t == JVal::STR &&
                (repo->str.rfind("https://github.com/" + cfg.repo, 0) == 0 ||
                 repo->str == cfg.repo)) {
                hit = true;
            }
            if (!hit && src && src->t == JVal::STR &&
                src->str.find(cfg.repo + "@") != string::npos) {
                hit = true;
            }
            if (hit && n && n->t == JVal::STR) {
                bool dup = false;
                for (auto& u : *users) if (u == n->str) dup = true;
                if (!dup) users->push_back(n->str);
            }
        }
    }
    /* legacy global installed.toml mirror */
    string legacy = read_file(mozhi_home() + "/installed.toml", 4 * 1024 * 1024);
    if (!legacy.empty() && cfg.kind == "github" &&
        legacy.find(cfg.repo) != string::npos) {
        /* names live in pkg.json when present; only add a generic hit when
         * no name-level detection happened above */
        if (users->empty()) users->push_back("(recorded in ~/.mozhi/installed.toml)");
    }
    /* libs ledgers (global + local) */
    for (int g = 1; g >= 0; g--) {
        string lp = libs_root(g != 0) + "/.mozhi-libs.json";
        string text = read_file(lp, 4 * 1024 * 1024);
        if (text.empty()) continue;
        JVal root;
        JParser jp(text);
        if (!jp.parse(&root) || root.t != JVal::OBJ) continue;
        for (auto& kv : root.obj) {
            const JVal* reg = kv.second.get("registry");
            if (reg && reg->t == JVal::STR && reg->str == cfg.name) {
                bool dup = false;
                for (auto& u : *users) if (u == kv.first) dup = true;
                if (!dup) users->push_back(kv.first);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* subcommand implementations                                          */
/* ------------------------------------------------------------------ */

struct RgFlags {
    string branch;
    string path;
    string name;
    bool force = false;
    bool priv = false;
};

/* Parse an `rg add` spec into a registry descriptor (npm parseSpec). */
static bool parse_spec(const string& spec, RgRegistry* out, string* err, int* rgcode) {
    out->kind.clear();
    if (spec.rfind("http://", 0) == 0 || spec.rfind("https://", 0) == 0) {
        out->kind = "url";
        out->url = spec;
        while (out->url.size() && out->url[out->url.size() - 1] == '/') out->url.pop_back();
        return true;
    }
    if (spec.rfind("file://", 0) == 0) {
        string dir = spec.substr(7);
        if (!dir_exists(dir)) {
            *err = "file:// path does not exist: " + dir;
            *rgcode = 1001;
            return false;
        }
        out->kind = "local";
        char* real = realpath(dir.c_str(), NULL);
        out->dir = real ? real : dir;
        free(real);
        return true;
    }
    bool path_like = spec.rfind("./", 0) == 0 || spec.rfind("../", 0) == 0 ||
                     spec.rfind("/", 0) == 0 || dir_exists(spec);
    if (path_like) {
        if (!dir_exists(spec)) {
            *err = "local registry path is not a directory: " + spec;
            *rgcode = 1001;
            return false;
        }
        out->kind = "local";
        char* real = realpath(spec.c_str(), NULL);
        out->dir = real ? real : spec;
        free(real);
        return true;
    }
    /* github user/repo */
    size_t slash = spec.find('/');
    bool repo_ok = slash != string::npos && slash > 0 && slash + 1 < spec.size() &&
                   spec.find('/', slash + 1) == string::npos;
    if (repo_ok) {
        for (char c : spec) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-' || c == '/')) {
                repo_ok = false;
                break;
            }
        }
    }
    if (repo_ok) {
        out->kind = "github";
        out->repo = spec;
        return true;
    }
    *err = "invalid registry spec: " + spec;
    *rgcode = 1001;
    return false;
}

static bool add_registry(const string& spec, const RgFlags& flags) {
    RgRegistry parsed;
    string err;
    int rgcode = 0;
    if (!parse_spec(spec, &parsed, &err, &rgcode)) {
        const char* hint =
            rgcode == 1001 && parsed.kind.empty()
                ? "use <user>/<repo> (GitHub), https://... (URL) or a local directory path"
                : NULL;
        rg_diag(rgcode == 1001 ? "RG1001" : "RG1001", err, hint);
        return false;
    }

    string name = flags.name;
    if (name.empty()) {
        if (parsed.kind == "github") {
            name = parsed.repo.substr(parsed.repo.find('/') + 1);
        } else if (parsed.kind == "url") {
            string u = parsed.url;
            while (u.size() && u[u.size() - 1] == '/') u.pop_back();
            size_t slash = u.rfind('/');
            name = slash == string::npos ? u : u.substr(slash + 1);
        } else {
            size_t slash = parsed.dir.rfind('/');
            name = slash == string::npos ? parsed.dir : parsed.dir.substr(slash + 1);
        }
    }
    if (name.empty() || !rg_name_ok(name)) {
        rg_diag("RG1001",
                "cannot derive a valid registry name from " + spec + " — pass --name <name>",
                "registry names must match [A-Za-z_][A-Za-z0-9_-]*");
        return false;
    }

    RgRegistry cfg;
    cfg.name = name;
    cfg.kind = parsed.kind;
    cfg.repo = parsed.repo;
    cfg.branch = flags.branch.empty() ? "main" : flags.branch;
    cfg.url = parsed.url;
    cfg.dir = parsed.dir;
    cfg.subpath = flags.path;
    while (cfg.subpath.size() && cfg.subpath[0] == '/') cfg.subpath.erase(cfg.subpath.begin());
    while (cfg.subpath.size() && cfg.subpath[cfg.subpath.size() - 1] == '/') cfg.subpath.pop_back();
    cfg.priv = flags.priv;
    cfg.added = now_iso();

    vector<RgRegistry> existing;
    load_config(&existing);
    for (auto& r : existing) {
        if (r.name == name) {
            rg_diag("RG1002",
                    "a registry named \"" + name + "\" is already configured (" +
                        registry_source_label(r) + ")",
                    ("remove it first: mz i rg remove " + r.name + " — or rename with --name")
                        .c_str());
            return false;
        }
        if (registry_source_label(r) == registry_source_label(cfg)) {
            rg_diag("RG1002", "this registry source is already configured as \"" + r.name + "\"",
                    ("remove it first: mz i rg remove " + r.name).c_str());
            return false;
        }
    }

    /* fail fast: a registry that cannot be loaded is not added */
    RgLoaded loaded;
    if (!load_registry(cfg, true, 12000, &loaded)) {
        string hint;
        if (loaded.rgcode == 3001) {
            hint = "if the repository is private: export GITHUB_TOKEN=<token with repo read "
                   "access>, or put {\"github\": \"<token>\"} in ~/.mozhi/auth.json (chmod 600)";
        } else if (loaded.rgcode == 2001) {
            hint = "check your connection; `mz i rg update` refreshes caches";
        } else if (loaded.rgcode == 2004) {
            hint = "registries carry mozhi-registry.json at the repo root or the --path subdirectory";
        } else if (loaded.rgcode == 2002 || loaded.rgcode == 2003) {
            hint = "the registry author must fix the file; `mz i rg update` re-fetches once it is valid";
        }
        rg_diag(("RG" + std::to_string(loaded.rgcode)).c_str(), loaded.err,
                hint.empty() ? NULL : hint.c_str());
        return false;
    }

    existing.push_back(cfg);
    if (!save_config(existing)) {
        rg_diag("RG1001", "cannot write " + registries_file(), NULL);
        return false;
    }
    printf("registry added: %s  [%s]  — %zu package(s)\n", cfg.name.c_str(), cfg.kind.c_str(),
           loaded.packages.size());
    printf("  source: %s\n", loaded.source.c_str());
    printf("  try:    mz i rg search <pkg>   -   mz install <pkg>\n");
    return true;
}

static int list_cmd() {
    vector<RgRegistry> regs;
    load_config(&regs);
    printf("configured registries (%zu added + default):\n", regs.size());
    printf("  mozhi (default)  [default]  %s\n", default_registry_url().c_str());
    for (auto& r : regs) {
        RgCache cached;
        string line = "  " + r.name + "  [" + r.kind + "]  " + registry_source_label(r);
        if (read_cache(r.name, &cached)) {
            vector<RgPkg> pkgs;
            string rn, verr;
            int vcode = 0;
            bool ok = validate_manifest(cached.text, cached.path, &pkgs, &rn, &verr, &vcode);
            string count = ok ? std::to_string(pkgs.size()) : "?";
            line += "  (cached " + count +
                    " pkgs" + (cached.fetched_at.empty() ? "" : ", " + cached.fetched_at) + ")";
        } else {
            line += "  (no cache yet — run: mz i rg update)";
        }
        printf("%s\n", line.c_str());
    }
    return 0;
}

static int remove_registry(const string& name, bool force) {
    vector<RgRegistry> regs;
    load_config(&regs);
    size_t idx = regs.size();
    for (size_t i = 0; i < regs.size(); i++) {
        if (regs[i].name == name || registry_source_label(regs[i]) == name) {
            idx = i;
            break;
        }
    }
    if (idx == regs.size()) {
        rg_diag("RG1003", "no registry named \"" + name + "\" is configured",
                "list the configured registries: mz i rg list");
        return 1;
    }
    RgRegistry cfg = regs[idx];
    vector<string> users;
    registry_installed_users(cfg, &users);
    if (!users.empty() && !force) {
        string joined;
        for (size_t i = 0; i < users.size(); i++) {
            joined += users[i];
            if (i + 1 < users.size()) joined += ", ";
        }
        rg_diag("RG4001",
                "registry \"" + cfg.name + "\" cannot be removed — packages installed from it: " +
                    joined,
                "uninstall them first (mz uninstall <pkg>), or use --force to keep the packages "
                "but forget the registry");
        return 1;
    }
    regs.erase(regs.begin() + (long)idx);
    save_config(regs);
    clear_cache(cfg.name);
    printf("registry removed: %s  (%s)\n", cfg.name.c_str(), registry_source_label(cfg).c_str());
    if (!users.empty() && force) {
        printf("  note: packages kept installed: ");
        for (size_t i = 0; i < users.size(); i++) {
            printf("%s%s", users[i].c_str(), i + 1 < users.size() ? ", " : "");
        }
        printf("\n");
    }
    return 0;
}

static int update_cmd(const string& name) {
    vector<RgRegistry> regs;
    load_config(&regs);
    vector<RgRegistry> targets;
    for (auto& r : regs) {
        if (name.empty() || r.name == name) targets.push_back(r);
    }
    if (!name.empty() && targets.empty()) {
        rg_diag("RG1003", "no registry named \"" + name + "\" is configured",
                "list the configured registries: mz i rg list");
        return 1;
    }
    int failed = 0;
    /* default registry first (its cache feeds installs too) */
    {
        vector<RgPkg> pkgs;
        string source;
        bool from_cache = false;
        string err;
        int rgcode = 0;
        if (load_default_registry(true, &pkgs, &source, &from_cache, &err, &rgcode)) {
            printf("updated: mozhi (default)  — %zu packages  (%s)\n", pkgs.size(), source.c_str());
        } else {
            failed++;
            fprintf(stderr, "failed:  mozhi (default)  — %s\n", err.c_str());
        }
    }
    for (auto& cfg : targets) {
        RgLoaded loaded;
        if (load_registry(cfg, true, 10000, &loaded)) {
            printf("updated: %s  — %zu packages  (%s)\n", cfg.name.c_str(),
                   loaded.packages.size(), loaded.source.c_str());
        } else {
            failed++;
            fprintf(stderr, "failed:  %s  — %s\n", cfg.name.c_str(), loaded.err.c_str());
        }
    }
    if (failed) {
        fprintf(stderr,
                "%d registry update(s) failed — cached metadata is still used for installs\n",
                failed);
        return 1;
    }
    return 0;
}

static int search_cmd(const string& query) {
    struct Group {
        string name;
        string source;
        vector<RgPkg> pkgs;
        bool cached;
    };
    vector<Group> groups;
    vector<string> failures;

    {
        vector<RgPkg> pkgs;
        string source;
        bool from_cache = false;
        string err;
        int rgcode = 0;
        if (load_default_registry(false, &pkgs, &source, &from_cache, &err, &rgcode)) {
            groups.push_back(Group{"mozhi (default)", source, pkgs, from_cache});
        } else {
            failures.push_back("mozhi (default): " + err);
        }
    }
    vector<RgRegistry> regs;
    load_config(&regs);
    for (auto& cfg : regs) {
        RgLoaded loaded;
        if (load_registry(cfg, false, 10000, &loaded)) {
            if (!loaded.warn.empty()) {
                fprintf(stderr, "mz: note: %s\n", loaded.warn.c_str());
            }
            groups.push_back(Group{cfg.name, loaded.source, loaded.packages, loaded.from_cache});
        } else {
            failures.push_back(cfg.name + ": " + loaded.err);
        }
    }
    if (groups.empty()) {
        fprintf(stderr, "mz: error RG2001: no registry could be reached:\n");
        for (auto& f : failures) fprintf(stderr, "  %s\n", f.c_str());
        return 1;
    }

    string q = query;
    for (auto& c : q) c = (char)tolower((unsigned char)c);

    size_t hits = 0;
    for (auto& g : groups) {
        vector<const RgPkg*> found;
        for (auto& p : g.pkgs) {
            if (search_match(p, q)) found.push_back(&p);
        }
        if (found.empty()) continue;
        hits += found.size();
        printf("registry %s%s — %s:\n", g.name.c_str(), g.cached ? " (cache)" : "",
               g.source.c_str());
        for (auto* p : found) {
            string ver = p->version.empty()
                             ? "(" + std::to_string(p->versions.size()) + " versions)"
                             : "v" + p->version;
            printf("  %s  %s%s\n", p->name.c_str(), ver.c_str(),
                   p->description.empty() ? "" : ("  — " + p->description).c_str());
        }
        printf("\n");
    }
    for (auto& f : failures) {
        fprintf(stderr, "mz: note: registry unreachable: %s\n", f.c_str());
    }
    if (!hits) {
        printf("(no matches for \"%s\")\n", query.c_str());
        printf("  add more registries:  mz i rg add <user>/<repo>\n");
    } else {
        printf("%zu match(es) across %zu registry(ies)\n", hits, groups.size());
    }
    return 0;
}

static void rg_usage() {
    printf("usage: mz i rg <command>\n");
    printf("  mz i rg                       show this help + the configured registries\n");
    printf("  mz i rg add <user>/<repo>     register a GitHub-hosted registry\n");
    printf("      aliases: mz add rg <user>/<repo>   ·  also accepts https://... and ./local/dir\n");
    printf("      options: --branch <b> (default main) · --path <sub/dir> · --name <alias>\n");
    printf("  mz i rg list                  list configured registries (alias: mz rg list)\n");
    printf("  mz i rg remove <name>         safely remove a registry (--force overrides)\n");
    printf("  mz i rg update [name]         refresh registry metadata caches\n");
    printf("  mz i rg search <pkg>          search packages across all registries\n");
    printf("\n");
    printf("config:  %s\n", registries_file().c_str());
    printf("auth:    $GITHUB_TOKEN (or $MOZHI_GH_TOKEN / $GH_TOKEN, or ~/.mozhi/auth.json chmod 600)\n");
    printf("         tokens are never written to source files, config files or commits\n");
    printf("cache:   %s\n", cache_dir().c_str());
}

/* ------------------------------------------------------------------ */
/* router                                                              */
/* ------------------------------------------------------------------ */

extern "C" int cmd_rg(int argc, char** argv) {
    RgFlags flags;
    vector<string> pos;
    for (int i = 0; i < argc; i++) {
        string a = argv[i];
        if ((a == "--branch" || a == "-b") && i + 1 < argc) {
            flags.branch = argv[++i];
            if (flags.branch.empty()) flags.branch = "main";
        } else if (a == "--path" && i + 1 < argc) {
            flags.path = argv[++i];
        } else if (a == "--name" && i + 1 < argc) {
            flags.name = argv[++i];
        } else if (a == "--force") {
            flags.force = true;
        } else if (a == "--private") {
            flags.priv = true;
        } else {
            pos.push_back(a);
        }
    }
    string sub = pos.empty() ? "help" : pos[0];
    if (sub == "help" || sub == "--help" || sub == "-h") {
        rg_usage();
        printf("\n");
        list_cmd();
        return 0;
    }
    if (sub == "add") {
        if (pos.size() < 2) {
            rg_diag("RG1001", "`rg add` needs a registry: <user>/<repo>, https://... or ./dir",
                    "example: mz i rg add mozhi-cb/mzpkg");
            return 1;
        }
        return add_registry(pos[1], flags) ? 0 : 1;
    }
    if (sub == "list" || sub == "ls") return list_cmd();
    if (sub == "remove" || sub == "rm") {
        if (pos.size() < 2) {
            rg_diag("RG1001", "`rg remove` needs a registry name — see: mz i rg list", NULL);
            return 1;
        }
        return remove_registry(pos[1], flags.force);
    }
    if (sub == "update") {
        return update_cmd(pos.size() > 1 ? pos[1] : string());
    }
    if (sub == "search") {
        if (pos.size() < 2) {
            rg_diag("RG1001", "`rg search` needs a query — example: mz i rg search Random", NULL);
            return 1;
        }
        return search_cmd(pos[1]);
    }
    rg_diag("RG1001", "unknown rg subcommand: " + sub,
            "subcommands: add <spec> · list · remove <name> · update [name] · search <pkg> · help");
    return 1;
}

/* ------------------------------------------------------------------ */
/* install integration (called from mz_pkgman.cpp install_one)         */
/* ------------------------------------------------------------------ */

static bool set_buf(char* dst, size_t cap, const string& v) {
    if (v.size() >= cap) return false;
    memcpy(dst, v.c_str(), v.size() + 1);
    return true;
}

static void fill_entry(const RgPkg& p, const string& reg_name, const string& reg_kind,
                       const RgRegistry& cfg, MzRgEntry* out) {
    memset(out, 0, sizeof(*out));
    set_buf(out->name, sizeof(out->name), p.name);
    bool relative = !p.source.empty() || (!p.install.empty() && p.repo.empty());
    set_buf(out->kind, sizeof(out->kind), relative ? "relative" : "release");
    set_buf(out->registry, sizeof(out->registry), reg_name);
    set_buf(out->registry_kind, sizeof(out->registry_kind), reg_kind);
    /* release entries carry their own repo slug (the release lives there);
     * relative entries are served from the REGISTRY's repo/url/dir */
    set_buf(out->repo, sizeof(out->repo), relative && cfg.kind == "github" ? cfg.repo : p.repo);
    set_buf(out->branch, sizeof(out->branch), cfg.kind == "github" && !cfg.branch.empty() ? cfg.branch : "main");
    string tag = p.tag;
    if (tag.empty() && p.has_versions) tag = p.rel_tag;
    set_buf(out->tag, sizeof(out->tag), tag);
    string src = p.source.empty() ? p.install : p.source;
    set_buf(out->source, sizeof(out->source), src);
    set_buf(out->import_as, sizeof(out->import_as),
            p.import_as.empty() ? p.name : p.import_as);
    set_buf(out->version, sizeof(out->version), p.version);
    set_buf(out->url, sizeof(out->url), cfg.url);
    set_buf(out->dir, sizeof(out->dir), cfg.dir);
    set_buf(out->subpath, sizeof(out->subpath), cfg.subpath);
}

extern "C" int mz_rg_resolve_bare(const char* name, MzRgEntry* out) {
    if (!name || !name[0] || !out) return MZ_RG_NOT_FOUND;
    memset(out, 0, sizeof(*out));

    /* 1. default registry index (network first, cache fallback) */
    {
        vector<RgPkg> pkgs;
        string source;
        bool from_cache = false;
        string err;
        int rgcode = 0;
        if (load_default_registry(false, &pkgs, &source, &from_cache, &err, &rgcode)) {
            const RgPkg* hit = find_package(pkgs, name);
            if (hit) {
                RgRegistry virtual_default;
                virtual_default.kind = "github"; /* default index serves github release pkgs */
                virtual_default.branch = "main";
                fill_entry(*hit, "mozhi (default)", "default", virtual_default, out);
                return MZ_RG_OK;
            }
        }
    }

    /* 2. added registries (network first, cached copies offline) */
    vector<RgRegistry> regs;
    load_config(&regs);
    vector<string> errors;
    for (auto& cfg : regs) {
        RgLoaded loaded;
        if (!load_registry(cfg, false, 10000, &loaded)) {
            errors.push_back(cfg.name + ": " + loaded.err);
            continue;
        }
        if (!loaded.warn.empty()) {
            fprintf(stderr, "mz: note: %s\n", loaded.warn.c_str());
        }
        const RgPkg* hit = find_package(loaded.packages, name);
        if (hit) {
            RgPkg p = *hit;
            resolve_versions_entry(&p);
            fill_entry(p, cfg.name, cfg.kind, cfg, out);
            return MZ_RG_OK;
        }
    }

    /* 3. nothing found: surface real causes when every registry failed */
    if (!errors.empty() && errors.size() == regs.size() && !regs.empty()) {
        string joined;
        for (size_t i = 0; i < errors.size(); i++) {
            joined += "  " + errors[i] + (i + 1 < errors.size() ? "\n" : "");
        }
        rg_diag("RG2001", "no configured registry could be reached:\n" + joined,
                "`mz i rg update` refreshes cached metadata so installs work offline");
        return MZ_RG_ERROR;
    }
    return MZ_RG_NOT_FOUND;
}

extern "C" int mz_rg_fetch_relative(const MzRgEntry* e, char* dest, size_t destcap,
                                    char* errbuf, size_t errcap) {
    auto fail = [&](const char* code, const string& msg, const char* help) {
        rg_diag(code, msg, help);
        if (errbuf && errcap > 0) snprintf(errbuf, errcap, "%s", msg.c_str());
        return -1;
    };
    string src = e->source;
    while (src.size() && src[0] == '/') src.erase(src.begin());
    if (src.empty() || src.find("..") != string::npos || src.find('\\') != string::npos) {
        return fail("PKG001", "registry entry \"" + string(e->name) +
                                  "\" has an invalid relative source: " + src,
                    NULL);
    }
    string kind = e->registry_kind;
    string text, source;
    string err;
    int rgcode = 0;
    if (kind == "local") {
        if (!read_local_file(e->dir, e->subpath, src, &text, &source, &err, &rgcode)) {
            return fail("PKG001", err.c_str(), NULL);
        }
    } else if (kind == "github") {
        string prefix = e->subpath[0] ? string(e->subpath) + "/" : "";
        if (!fetch_repo_file(e->repo, e->branch[0] ? e->branch : "main", prefix + src, 15000,
                             &text, &source, &err, &rgcode)) {
            if (rgcode == 3001) {
                return fail("RG3001", err, "if the repository is private: export GITHUB_TOKEN=<token with repo read access>, or put {\"github\": \"<token>\"} in ~/.mozhi/auth.json (chmod 600)");
            }
            if (rgcode == 2001) {
                return fail("RG2001", err, "check your connection; `mz i rg update` refreshes caches");
            }
            return fail("RG2004", err,
                        "registry-relative packages live inside the registry repo");
        }
    } else if (kind == "url") {
        string base = e->url;
        while (base.size() && base[base.size() - 1] == '/') base.pop_back();
        string url = base + "/" + src;
        int http_code = 0;
        string net_err;
        if (!fetch_to_string(url, 15, RG_MANIFEST_CAP, NULL, &text, &http_code, &net_err)) {
            if (http_code == 0) {
                return fail("RG2001", "network error fetching " + url + " (" + net_err + ")",
                            "check your connection; `mz i rg update` refreshes caches");
            }
            return fail("PKG001", "download failed (HTTP " + std::to_string(http_code) + "): " + url,
                        NULL);
        }
        source = url;
    } else if (kind == "default") {
        string url = default_registry_url();
        if (url.rfind("file://", 0) == 0) {
            /* local default registry: relative sources live beside the
             * manifest file (air-gapped setups and tests) */
            string file = url.substr(7);
            size_t slash = file.rfind('/');
            string dir = slash == string::npos ? string(".") : file.substr(0, slash);
            if (!read_local_file(dir, "", src, &text, &source, &err, &rgcode)) {
                return fail("PKG001", err.c_str(),
                            "registry-relative entries resolve inside the "
                            "default registry's directory");
            }
        } else {
            /* the remote default index is a single manifest file; relative
             * sources are repo-relative against its <owner>/<repo>/<branch> */
            string prefix;
            const string marker = "raw.githubusercontent.com/";
            size_t m = url.find(marker);
            if (m != string::npos) {
                string rest = url.substr(m + marker.size());
                size_t cut = rest.find('/', rest.find('/', rest.find('/') + 1) + 1);
                if (rest.find('/') != string::npos &&
                    rest.find('/', rest.find('/') + 1) != string::npos &&
                    cut != string::npos) {
                    prefix = raw_base() + "/" + rest.substr(0, cut) + "/";
                }
            }
            if (prefix.empty()) {
                return fail("PKG001",
                            "relative packages are not supported by the configured default registry",
                            "registry-relative entries need a GitHub or directory registry (mz i rg add)");
            }
            string url_full = prefix + src;
            int http_code = 0;
            string net_err;
            if (!fetch_to_string(url_full, 15, RG_MANIFEST_CAP, NULL, &text, &http_code, &net_err)) {
                if (http_code == 0) {
                    return fail("RG2001", "network error fetching " + url_full + " (" + net_err + ")",
                                "check your connection; `mz i rg update` refreshes caches");
                }
                return fail("PKG001",
                            "download failed (HTTP " + std::to_string(http_code) + "): " + url_full,
                            NULL);
            }
            source = url_full;
        }
    } else {
        return fail("RG1001", "registry \"" + string(e->registry) + "\" has unknown kind: " + kind,
                    NULL);
    }
    if (text.size() < 10) {
        return fail("PKG001", "registry-relative source looks empty: " + src + " (" + source + ")",
                    NULL);
    }
    string tmp = mozhi_home() + "/cache/.rg-rel-" + std::to_string((long)getpid()) + "-" +
                 std::to_string((unsigned long)time(NULL)) + ".mz";
    mkdirs(mozhi_home() + "/cache");
    if (!write_file_mode(tmp, text, 0644)) {
        return fail("PKG001", "cannot stage registry-relative package", NULL);
    }
    if (!set_buf(dest, destcap, tmp)) {
        unlink(tmp.c_str());
        return fail("PKG001", "staging path too long", NULL);
    }
    return 0;
}

/* SHA-256 of a file (vendored RFC 6234 implementation, same as pkgman) */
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
    for (int i = 0; i < (int)SHA256HashSize; i++) {
        *hex += hx[digest[i] >> 4];
        *hex += hx[digest[i] & 15];
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* release-tag fetch (GitHub API)                                      */
/* ------------------------------------------------------------------ */

extern "C" int mz_rg_fetch_release(const MzRgEntry* e, const char* pkg_name,
                                   char* dest, size_t destcap,
                                   char* sha_hex, size_t shacap,
                                   char* errbuf, size_t errcap) {
    auto fail = [&](const char* code, const string& msg, const char* help) {
        rg_diag(code, msg, help);
        if (errbuf && errcap > 0) snprintf(errbuf, errcap, "%s", msg.c_str());
        return -1;
    };
    string slug = e->repo;
    string tag = e->tag;
    string api_url = api_base() + "/repos/" + slug + "/releases/" +
                     (tag.empty() ? "latest" : ("tags/" + tag));
    string text;
    int http_code = 0;
    string net_err;
    if (!fetch_to_string(api_url, 20, 8 * 1024 * 1024, NULL, &text, &http_code, &net_err)) {
        if (http_code == 0) {
            return fail("RG2001",
                        "network error fetching release info for " + slug + " (" + net_err + ")",
                        "check your connection and try again");
        }
        if (http_code == 401 || http_code == 403) {
            return fail("RG3001", "release info for " + slug + " is not accessible (HTTP " +
                                      std::to_string(http_code) + ")",
                        "if the repository is private: export GITHUB_TOKEN=<token with repo read "
                        "access>, or put {\"github\": \"<token>\"} in ~/.mozhi/auth.json (chmod 600)");
        }
        return fail("PKG001",
                    "no release found in " + slug + (tag.empty() ? "" : " for tag " + tag),
                    "packages install from tagged releases carrying <name>.mz.pkg.zip assets");
    }
    JVal release;
    {
        JParser jp(text);
        if (!jp.parse(&release) || release.t != JVal::OBJ) {
            return fail("PKG001", "release info for " + slug + " is not valid JSON", NULL);
        }
    }
    const JVal* assets = release.get("assets");
    if (!assets || assets->t != JVal::ARR) {
        return fail("PKG001", "release " + slug + " carries no assets", NULL);
    }
    string repo_base = slug.substr(slug.find('/') + 1);
    const JVal* chosen = NULL;
    const JVal* checksum_asset = NULL;
    string want_pkg1 = string(pkg_name) + ".mz.pkg.zip";
    string want_pkg2 = repo_base + ".mz.pkg.zip";
    int pkg_zip_hits = 0;
    const JVal* single = NULL;
    for (auto& a : assets->arr) {
        if (a.t != JVal::OBJ) continue;
        const JVal* n = a.get("name");
        const JVal* u = a.get("url");
        if (!n || n->t != JVal::STR || !u || u->t != JVal::STR) continue;
        if (n->str == "checksums-sha256.txt") checksum_asset = &a;
        if (n->str == want_pkg1) chosen = &a;
        else if (!chosen && n->str == want_pkg2) chosen = &a;
        if (n->str.size() > 10 && n->str.rfind(".mz.pkg.zip") == n->str.size() - 11) {
            pkg_zip_hits++;
            single = &a;
        }
    }
    if (!chosen) {
        if (pkg_zip_hits == 1) chosen = single;
    }
    if (!chosen) {
        string found;
        for (size_t i = 0; i < assets->arr.size(); i++) {
            const JVal* n = assets->arr[i].get("name");
            if (n && n->t == JVal::STR) {
                found += (i ? ", " : "") + n->str;
            }
        }
        string tag_label = release.get("tag_name") && release.get("tag_name")->t == JVal::STR
                               ? release.get("tag_name")->str
                               : (tag.empty() ? "latest" : tag);
        return fail("PKG001",
                    "release " + tag_label + " in " + slug + " has no <name>.mz.pkg.zip asset" +
                        (found.empty() ? " — found: none" : " — found: " + found),
                    "packages install from tagged releases carrying <name>.mz.pkg.zip assets");
    }

    string asset_name = chosen->get("name") ? chosen->get("name")->str : "";
    string asset_url = chosen->get("url") ? chosen->get("url")->str : "";

    /* expected checksum from the release's checksums-sha256.txt (optional) */
    string want_sha;
    if (checksum_asset && checksum_asset->get("url")) {
        string sum_text;
        int hc = 0;
        string ne;
        if (fetch_to_string(checksum_asset->get("url")->str, 20, 8 * 1024 * 1024,
                            "application/octet-stream", &sum_text, &hc, &ne) &&
            !sum_text.empty()) {
            string lower_name = asset_name;
            for (auto& c : lower_name) c = (char)tolower((unsigned char)c);
            size_t pos = 0;
            while (pos < sum_text.size()) {
                size_t eol = sum_text.find('\n', pos);
                if (eol == string::npos) eol = sum_text.size();
                string line = trim(sum_text.substr(pos, eol - pos));
                pos = eol + 1;
                if (line.empty() || line[0] == '#') continue;
                size_t sp = line.find_first_of(" \t");
                if (sp == string::npos) continue;
                string hex = line.substr(0, sp);
                string fname = trim(line.substr(sp + 1));
                if (!fname.empty() && fname[0] == '*') fname.erase(fname.begin());
                for (auto& c : fname) c = (char)tolower((unsigned char)c);
                if (fname == lower_name) { want_sha = hex; break; }
            }
        }
    }

    /* download the asset (API asset URL + octet-stream: works with a token
     * for private registries and without one for public repos) */
    string zpath = mozhi_home() + "/cache/.rg-rel-" + std::to_string((long)getpid()) + "-" +
                   std::to_string((unsigned long)time(NULL)) + ".pkg.zip";
    mkdirs(mozhi_home() + "/cache");
    unlink(zpath.c_str());
    int hc2 = 0;
    string ne2;
    if (!rg_curl(asset_url, zpath, 120, RG_ASSET_CAP, "application/octet-stream", &hc2, &ne2)) {
        unlink(zpath.c_str());
        if (hc2 == 0) {
            return fail("RG2001", "download failed for " + asset_name + " (" + ne2 + ")",
                        "check your connection and try again");
        }
        return fail("PKG001", "download failed (HTTP " + std::to_string(hc2) + "): " + asset_name,
                    NULL);
    }

    /* verify */
    {
        string got;
        char hex[128];
        if (file_sha256_hex(zpath, &got) && got.size() == 64) {
            snprintf(hex, sizeof(hex), "%s", got.c_str());
            if (!want_sha.empty()) {
                string want = want_sha;
                for (auto& c : want) c = (char)tolower((unsigned char)c);
                string got = string(hex);
                for (auto& c : got) c = (char)tolower((unsigned char)c);
                if (want != got) {
                    unlink(zpath.c_str());
                    return fail("PKG001",
                                "the artifact does not match the published checksum and was NOT installed",
                                "re-check the registry release; if it was republished, run `mz i rg update`");
                }
            }
            if (sha_hex && shacap > 0) snprintf(sha_hex, shacap, "%s", hex);
        } else {
            /* checksum unavailable — proceed without it (matches npm, which
             * verifies only when a checksum is published) */
            if (sha_hex && shacap > 0) sha_hex[0] = '\0';
        }
    }

    if (!set_buf(dest, destcap, zpath)) {
        unlink(zpath.c_str());
        return fail("PKG001", "staging path too long", NULL);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* libs ledger (registry-relative single-file installs)                */
/* ------------------------------------------------------------------ */

static string libs_ledger_path(bool global_scope) {
    return libs_root(global_scope) + "/.mozhi-libs.json";
}

static bool read_ledger(bool global_scope, JVal* out);
static bool write_ledger(bool global_scope, const JVal& ledger);

extern "C" int mz_rg_install_lib(const char* text, size_t textlen, const char* alias,
                                 const char* version, const char* registry,
                                 const char* source_label, char* dest, size_t destcap) {
    if (!text || !alias || !alias[0]) return -1;
    string rel = string(alias) + ".mz";
    string root = libs_root(true); /* single-file libs are global (npm parity) */
    mkdirs(root);
    string target = root + "/" + rel;
    if (!write_file_mode(target, string(text, textlen), 0644)) return -1;
    JVal ledger;
    read_ledger(true, &ledger);
    /* drop any previous entry for this alias, then append the fresh one */
    JVal updated;
    updated.t = JVal::OBJ;
    for (auto& kv : ledger.obj) {
        if (kv.first == alias) continue;
        updated.obj.push_back(kv);
    }
    JVal rec;
    rec.t = JVal::OBJ;
    auto set_str = [&](const char* k, const string& v) {
        JVal s;
        s.t = JVal::STR;
        s.str = v;
        rec.obj.push_back({k, s});
    };
    set_str("path", rel);
    if (version && version[0]) set_str("version", version);
    if (registry && registry[0]) set_str("registry", registry);
    if (source_label && source_label[0]) set_str("source", source_label);
    set_str("installed_at", now_iso());
    updated.obj.push_back({string(alias), rec});
    if (!write_ledger(true, updated)) return -1;
    if (dest && destcap > 0) snprintf(dest, destcap, "%s", target.c_str());
    return 0;
}

static bool read_ledger(bool global_scope, JVal* out) {
    string text = read_file(libs_ledger_path(global_scope), 4 * 1024 * 1024);
    if (text.empty()) {
        out->t = JVal::OBJ;
        return true;
    }
    JParser jp(text);
    if (!jp.parse(out) || out->t != JVal::OBJ) {
        out->t = JVal::OBJ;
    }
    return true;
}

static bool write_ledger(bool global_scope, const JVal& ledger) {
    mkdirs(libs_root(global_scope));
    string json = "{\n";
    bool first = true;
    for (auto& kv : ledger.obj) {
        if (!first) json += ",\n";
        first = false;
        json += "  \"" + json_escape(kv.first) + "\": {\n";
        const JVal* path = kv.second.get("path");
        const JVal* version = kv.second.get("version");
        const JVal* registry = kv.second.get("registry");
        const JVal* source = kv.second.get("source");
        const JVal* at = kv.second.get("installed_at");
        if (path && path->t == JVal::STR) {
            json += "    \"path\": \"" + json_escape(path->str) + "\"";
        }
        if (version && version->t == JVal::STR) {
            json += ",\n    \"version\": \"" + json_escape(version->str) + "\"";
        }
        if (registry && registry->t == JVal::STR) {
            json += ",\n    \"registry\": \"" + json_escape(registry->str) + "\"";
        }
        if (source && source->t == JVal::STR) {
            json += ",\n    \"source\": \"" + json_escape(source->str) + "\"";
        }
        if (at && at->t == JVal::STR) {
            json += ",\n    \"installed_at\": \"" + json_escape(at->str) + "\"";
        }
        json += "\n  }";
    }
    json += "\n}\n";
    return write_file_mode(libs_ledger_path(global_scope), json, 0644);
}

extern "C" int mz_rg_uninstall_lib(const char* name, int global_scope) {
    if (!name || !name[0]) return 0;
    JVal ledger;
    read_ledger(global_scope != 0, &ledger);
    const JVal* rec = ledger.get(name);
    if (!rec) return 0;
    string rel;
    const JVal* path = rec->get("path");
    if (path && path->t == JVal::STR) rel = path->str;
    if (!rel.empty() && rel.find("..") == string::npos && rel[0] != '/') {
        unlink((libs_root(global_scope != 0) + "/" + rel).c_str());
    }
    JVal updated;
    updated.t = JVal::OBJ;
    for (auto& kv : ledger.obj) {
        if (kv.first == name) continue;
        updated.obj.push_back(kv);
    }
    write_ledger(global_scope != 0, updated);
    return 1;
}

extern "C" int mz_rg_ledger_lines(int global_scope, char* buf, size_t cap) {
    if (!buf || cap == 0) return 0;
    buf[0] = '\0';
    JVal ledger;
    read_ledger(global_scope != 0, &ledger);
    string out;
    int count = 0;
    for (auto& kv : ledger.obj) {
        string version;
        const JVal* v = kv.second.get("version");
        if (v && v->t == JVal::STR) version = v->str;
        string registry;
        const JVal* r = kv.second.get("registry");
        if (r && r->t == JVal::STR) registry = r->str;
        out += kv.first + "  " + (version.empty() ? "-" : version) +
               (registry.empty() ? "" : "  (registry " + registry + ")") + "\n";
        count++;
    }
    if (!out.empty() && out.size() < cap) {
        memcpy(buf, out.c_str(), out.size() + 1);
    }
    return count;
}
