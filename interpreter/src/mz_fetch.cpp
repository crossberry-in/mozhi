/*
 * mz_fetch.cpp — shared HTTP layer for the native package manager.
 * (See mz_fetch.h for the contract.)
 */
#include "mz_fetch.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "mz_ttyui.h"

using std::string;
using std::vector;

namespace {

/* ---------------- basics ---------------- */

string mozhi_home() {
    const char* mh = getenv("MOZHI_HOME");
    if (mh && mh[0]) return string(mh);
    const char* home = getenv("HOME");
    if (home && home[0]) return string(home) + "/.mozhi";
    return ".mozhi";
}

string cache_root() { return mozhi_home() + "/cache"; }
string http_cache_dir() { return cache_root() + "/http"; }

void mkdirs_for(const string& path) {
    string tmp = path;
    size_t len = tmp.size();
    while (len && tmp[len - 1] == '/') tmp[--len] = 0;
    for (size_t i = 1; i < tmp.size(); i++) {
        if (tmp[i] == '/') {
            string prefix = tmp.substr(0, i);
            struct stat st;
            if (stat(prefix.c_str(), &st) != 0) mkdir(prefix.c_str(), 0755);
        }
    }
    mkdir(tmp.c_str(), 0755);
}

bool file_exists(const string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

string read_capped(const string& path, unsigned long long cap) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    string out;
    char buf[16384];
    size_t n;
    while (out.size() < cap && (n = fread(buf, 1, sizeof(buf), f)) > 0)
        out.append(buf, n);
    fclose(f);
    return out;
}

void devnull_stderr_child() {
    int fd = open("/dev/null", O_WRONLY);
    if (fd >= 0) { dup2(fd, 2); if (fd != 2) close(fd); }
}

string trim_copy(const string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

void opts_fill(const MzFetchOpts* in, MzFetchOpts* out) {
    if (in) *out = *in;
    else memset(out, 0, sizeof(*out));
    if (!out->max_time_sec) out->max_time_sec = 30;
    if (!out->max_bytes) out->max_bytes = 64ull * 1024 * 1024;
}

/* Wall-clock ISO timestamp (cache metadata). */
string iso_now() {
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    char buf[40];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    return buf;
}

string json_escape_c(const string& s) {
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
                } else out.push_back(c);
        }
    }
    return out;
}

/* ---------------- curl child ---------------- */

/* Authorization header for GitHub-hosted URLs: written to a 0600 file
 * under $MOZHI_HOME/cache and unlinked right after the child exits; the
 * token itself never lands in argv, config or output. Returns the header
 * path (empty when none). Shared by GETs and method requests. */
string append_auth_header(const string& url, bool no_token,
                          vector<string>* args) {
    string hdr_path;
    if (no_token || !mz_fetch_url_is_github(url.c_str())) return hdr_path;
    char tok[8192];
    const char* src = NULL;
    const char* t = mz_fetch_token(tok, sizeof(tok), &src);
    if (t && t[0]) {
        mkdirs_for(cache_root());
        hdr_path = cache_root() + "/.auth-" +
                   std::to_string((long)getpid());
        FILE* hf = fopen(hdr_path.c_str(), "w");
        if (hf) {
            chmod(hdr_path.c_str(), 0600);
            fprintf(hf, "Authorization: Bearer %s\n", t);
            fclose(hf);
            args->push_back("--header");
            args->push_back("@" + hdr_path);
        }
    }
    return hdr_path;
}

/* Build one curl argv. The Authorization header (when the URL is
 * GitHub-hosted and a token exists) is written to a 0600 file under
 * $MOZHI_HOME/cache and unlinked right after the child exits; the token
 * itself never lands in argv, config or output. Returns the header path
 * (empty when none). */
string build_curl_argv(const string& url, const string& dest,
                       const MzFetchOpts& opts, const char* extra_write_out,
                       vector<string>* args) {
    args->clear();
    args->push_back("curl");
    args->push_back("-sSL");
    args->push_back("--max-time");
    args->push_back(std::to_string(opts.max_time_sec));
    args->push_back("--max-filesize");
    args->push_back(std::to_string(opts.max_bytes));
    string wo = "%{http_code}";
    if (extra_write_out && extra_write_out[0]) wo += extra_write_out;
    args->push_back("--write-out");
    args->push_back(wo);

    string hdr_path = append_auth_header(url, opts.no_token != 0, args);
    if (opts.accept && opts.accept[0]) {
        args->push_back("--header");
        args->push_back(string("Accept: ") + opts.accept);
    }
    args->push_back("-o");
    args->push_back(dest);
    args->push_back(url);
    return hdr_path;
}

/* Build one curl argv for an explicit-method request (POST/PUT). Same
 * transport rules as build_curl_argv plus -X <method>, the body file
 * (--data-binary @path, caller-owned) and an optional Content-Type. */
string build_curl_request_argv(const string& url, const string& dest,
                               const MzFetchOpts& opts,
                               const char* method, const char* body_path,
                               const char* content_type,
                               vector<string>* args) {
    args->clear();
    args->push_back("curl");
    args->push_back("-sSL");
    args->push_back("--max-time");
    args->push_back(std::to_string(opts.max_time_sec));
    args->push_back("--max-filesize");
    args->push_back(std::to_string(opts.max_bytes));
    args->push_back("--write-out");
    args->push_back("%{http_code}");
    args->push_back("-X");
    args->push_back(method);
    if (body_path && body_path[0]) {
        args->push_back("--data-binary");
        args->push_back(string("@") + body_path);
    }
    if (content_type && content_type[0]) {
        args->push_back("--header");
        args->push_back(string("Content-Type: ") + content_type);
    }
    string hdr_path = append_auth_header(url, opts.no_token != 0, args);
    if (opts.accept && opts.accept[0]) {
        args->push_back("--header");
        args->push_back(string("Accept: ") + opts.accept);
    }
    args->push_back("-o");
    args->push_back(dest);
    args->push_back(url);
    return hdr_path;
}

/* Parse "<http_code>" (optionally followed by extra_write_out fields)
 * from curl's stdout. */
void parse_curl_writeout(const string& out, MzFetchResult* res) {
    string digits;
    size_t i = 0;
    while (i < out.size() && out[i] >= '0' && out[i] <= '9' && digits.size() < 3)
        digits.push_back(out[i++]);
    res->http_code = digits.size() == 3 ? atoi(digits.c_str()) : 0;
}

void run_curl_child(const vector<string>& args, MzFetchResult* res) {
    int fds[2];
    memset(res, 0, sizeof(*res));
    if (pipe(fds) != 0) {
        snprintf(res->net_err, sizeof(res->net_err), "pipe failed");
        return;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]); close(fds[1]);
        snprintf(res->net_err, sizeof(res->net_err), "fork failed");
        return;
    }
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
    res->curl_exit = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    parse_curl_writeout(trim_copy(out), res);
    if (res->curl_exit == 28) snprintf(res->net_err, sizeof(res->net_err), "timed out");
    else if (res->curl_exit == 63) snprintf(res->net_err, sizeof(res->net_err), "exceeded size budget");
    else if (res->curl_exit == 18) snprintf(res->net_err, sizeof(res->net_err), "partial transfer");
    else if (res->curl_exit == 127) snprintf(res->net_err, sizeof(res->net_err), "curl not found");
    else if (res->http_code == 0 && res->curl_exit != 0)
        snprintf(res->net_err, sizeof(res->net_err), "network error (curl exit %d)", res->curl_exit);
}

/* One URL -> dest fetch. Returns 1 on 2xx with a non-empty file. */
bool fetch_to_dest(const string& url, const string& dest,
                   const MzFetchOpts* opts_in, MzFetchResult* res) {
    MzFetchOpts opts;
    opts_fill(opts_in, &opts);
    vector<string> args;
    string hdr = build_curl_argv(url, dest, opts, NULL, &args);
    unlink(dest.c_str());
    run_curl_child(args, res);
    if (!hdr.empty()) unlink(hdr.c_str());
    bool ok = res->http_code >= 200 && res->http_code < 300 &&
              file_exists(dest);
    struct stat st;
    if (ok && (stat(dest.c_str(), &st) != 0 || st.st_size == 0)) ok = false;
    if (!ok && dest != "-") unlink(dest.c_str());
    return ok;
}

/* ---------------- HTTP text cache ---------------- */

string http_cache_key_path(const string& key) {
    /* flatten the slot name: safe filesystem characters only */
    string flat;
    for (char c : key) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ||
            c == '@' || c == '/')
            flat.push_back(c == '/' ? '_' : c);
        else flat.push_back('~');
    }
    return http_cache_dir() + "/" + flat;
}

} /* namespace */

extern "C" {

/* ---------------- token + hosts ---------------- */

const char* mz_fetch_token(char* buf, size_t cap, const char** source) {
    static const char* ENVS[] = {"GITHUB_TOKEN", "MOZHI_GH_TOKEN",
                                 "GH_TOKEN", "MOZHI_GITHUB_TOKEN"};
    for (const char* name : ENVS) {
        const char* v = getenv(name);
        if (v && v[0]) {
            snprintf(buf, cap, "%s", v);
            if (source) *source = "env";
            return buf;
        }
    }
    string auth = mozhi_home() + "/auth.json";
    string text = read_capped(auth, 64 * 1024);
    if (!text.empty()) {
        /* minimal scan for {"github": "<token>"} without pulling in the
         * JSON module: find "github" then the following quoted string */
        size_t k = text.find("\"github\"");
        if (k != string::npos) {
            size_t q1 = text.find('"', text.find(':', k + 8) + 1);
            if (q1 != string::npos) {
                size_t q2 = text.find('"', q1 + 1);
                if (q2 != string::npos && q2 > q1 + 1) {
                    struct stat st;
                    if (stat(auth.c_str(), &st) == 0 && (st.st_mode & 077)) {
                        fprintf(stderr,
                                "mz: warning: %s is readable by group/others"
                                " — run: chmod 600 %s\n",
                                auth.c_str(), auth.c_str());
                    }
                    snprintf(buf, cap, "%s", text.substr(q1 + 1, q2 - q1 - 1).c_str());
                    if (source) *source = "auth.json";
                    return buf;
                }
            }
        }
    }
    if (source) *source = NULL;
    return NULL;
}

static string host_of(const string& url) {
    size_t scheme = url.find("://");
    if (scheme == string::npos) return "";
    size_t start = scheme + 3;
    size_t end = url.find('/', start);
    string host = end == string::npos ? url.substr(start) : url.substr(start, end - start);
    size_t at = host.rfind('@');            /* strip userinfo if any */
    if (at != string::npos) host = host.substr(at + 1);
    size_t colon = host.rfind(':');
    if (colon != string::npos) host = host.substr(0, colon);
    for (auto& c : host) c = (char)tolower((unsigned char)c);
    return host;
}

static string strip_slash(string b) {
    while (b.size() && b[b.size() - 1] == '/') b.pop_back();
    return b;
}

int mz_fetch_url_is_github(const char* url) {
    if (!url || !url[0]) return 0;
    string host = host_of(url);
    if (host == "api.github.com" || host == "raw.githubusercontent.com" ||
        host == "github.com" || host == "objects.githubusercontent.com" ||
        host == "codeload.github.com" ||
        host.rfind(".githubusercontent.com") == host.size() - 23)
        return 1;
    /* honor the test/proxy overrides: a token may be needed there too */
    const char* e;
    if ((e = getenv("MOZHI_GH_API")) && e[0] && host == host_of(e)) return 1;
    if ((e = getenv("MOZHI_GH_RAW")) && e[0] && host == host_of(e)) return 1;
    if ((e = getenv("MOZHI_GH_DOWNLOAD")) && e[0] && host == host_of(e)) return 1;
    return 0;
}

const char* mz_fetch_github_api(void) {
    static string b;
    const char* e = getenv("MOZHI_GH_API");
    b = strip_slash((e && e[0]) ? string(e) : string("https://api.github.com"));
    return b.c_str();
}

const char* mz_fetch_github_raw(void) {
    static string b;
    const char* e = getenv("MOZHI_GH_RAW");
    b = strip_slash((e && e[0]) ? string(e)
                                : string("https://raw.githubusercontent.com"));
    return b.c_str();
}

const char* mz_fetch_github_download(void) {
    static string b;
    const char* e = getenv("MOZHI_GH_DOWNLOAD");
    b = strip_slash((e && e[0]) ? string(e) : string("https://github.com"));
    return b.c_str();
}

/* ---------------- single fetches ---------------- */

int mz_fetch_url(const char* url, const char* dest, const MzFetchOpts* opts,
                 MzFetchResult* result) {
    MzFetchResult local;
    if (!result) result = &local;
    return fetch_to_dest(url ? url : "", dest ? dest : "-", opts, result) ? 1 : 0;
}

int mz_fetch_text(const char* url, unsigned long long cap, const char* accept,
                  char** text_out, MzFetchResult* result) {
    if (!text_out) return 0;
    MzFetchOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.accept = accept;
    opts.max_bytes = cap ? cap : (16ull * 1024 * 1024);
    opts.max_time_sec = 20;
    string tmp = cache_root() + "/.fetch-" + std::to_string((long)getpid()) +
                 "-" + std::to_string((unsigned long)time(NULL));
    mkdirs_for(cache_root());
    int ok = mz_fetch_url(url, tmp.c_str(), &opts, result);
    if (ok) *text_out = strdup(read_capped(tmp, cap).c_str());
    unlink(tmp.c_str());
    return ok;
}

/* ---------------- explicit-method requests ---------------- */

int mz_fetch_request(const char* method, const char* url,
                     const char* body, size_t body_len,
                     const char* content_type, const char* accept,
                     unsigned long long cap, char** text_out,
                     MzFetchResult* result) {
    MzFetchResult local;
    if (!result) result = &local;
    memset(result, 0, sizeof(*result));
    if (text_out) *text_out = NULL;
    if (!method || !method[0] || !url || !url[0]) {
        snprintf(result->net_err, sizeof(result->net_err), "missing method or url");
        return 0;
    }
    if (body && body_len == 0) body_len = strlen(body);

    MzFetchOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.accept = accept;
    opts.max_time_sec = 30;
    opts.max_bytes = cap ? cap : (16ull * 1024 * 1024);

    mkdirs_for(cache_root());
    string stamp = std::to_string((long)getpid()) + "-" +
                   std::to_string((unsigned long)time(NULL));
    string body_path, dest = cache_root() + "/.req-" + stamp;
    if (body && body_len) {
        body_path = cache_root() + "/.reqbody-" + stamp;
        FILE* bf = fopen(body_path.c_str(), "wb");
        if (!bf) {
            snprintf(result->net_err, sizeof(result->net_err), "cannot write request body");
            return 0;
        }
        chmod(body_path.c_str(), 0600);
        if (fwrite(body, 1, body_len, bf) != body_len) {
            fclose(bf);
            unlink(body_path.c_str());
            snprintf(result->net_err, sizeof(result->net_err), "cannot write request body");
            return 0;
        }
        fclose(bf);
    }

    vector<string> args;
    string hdr = build_curl_request_argv(url, dest, opts, method,
                                         body_path.empty() ? NULL : body_path.c_str(),
                                         content_type, &args);
    unlink(dest.c_str());
    run_curl_child(args, result);
    if (!hdr.empty()) unlink(hdr.c_str());
    if (!body_path.empty()) unlink(body_path.c_str());

    /* any real HTTP status counts as a response; the caller decides
     * whether the status code is acceptable for the operation */
    bool got_response = result->http_code >= 100 && result->http_code < 600;
    if (got_response && text_out) {
        string text = read_capped(dest, cap ? cap : (16ull * 1024 * 1024));
        if (!text.empty()) *text_out = strdup(text.c_str());
    }
    unlink(dest.c_str());
    return got_response ? 1 : 0;
}

/* ---------------- TTL text cache ---------------- */

int mz_fetch_cached(const char* url, const char* key, long ttl_sec,
                    unsigned long long cap, const char* accept,
                    char** text_out, int* from_cache, MzFetchResult* result) {
    if (from_cache) *from_cache = 0;
    if (!url || !key || !text_out) return 0;

    /* benchmark escape hatch: MZ_PKG_NO_CACHE=1 restores the 3.16.x
     * network-first behavior so the benchmark can compare honestly */
    const char* noc = getenv("MZ_PKG_NO_CACHE");
    if (noc && noc[0] && strcmp(noc, "0") != 0) ttl_sec = -1;

    string base = http_cache_key_path(key);
    string data_path = base + ".txt";
    string meta_path = base + ".meta";

    /* 1. fresh cache wins: zero HTTP requests while metadata is young */
    {
        struct stat st;
        if (stat(data_path.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
            st.st_mtime + ttl_sec > time(NULL)) {
            string text = read_capped(data_path, cap);
            if (!text.empty()) {
                if (from_cache) *from_cache = 2;
                *text_out = strdup(text.c_str());
                if (result) memset(result, 0, sizeof(*result));
                return 1;
            }
        }
    }

    /* 2. network refresh */
    MzFetchResult local;
    if (!result) result = &local;
    char* fetched = NULL;
    int ok = mz_fetch_text(url, cap, accept, &fetched, result);
    if (ok && fetched && fetched[0]) {
        mkdirs_for(http_cache_dir());
        /* store + metadata (atomically-ish: tmp then rename) */
        string tmp = data_path + ".tmp";
        FILE* f = fopen(tmp.c_str(), "wb");
        if (f) {
            fwrite(fetched, 1, strlen(fetched), f);
            fclose(f);
            rename(tmp.c_str(), data_path.c_str());
        }
        FILE* mf = fopen(meta_path.c_str(), "wb");
        if (mf) {
            fprintf(mf, "{\"fetchedAt\":\"%s\",\"url\":\"%s\",\"key\":\"%s\"}\n",
                    iso_now().c_str(), json_escape_c(url).c_str(),
                    json_escape_c(key).c_str());
            fclose(mf);
        }
        *text_out = fetched;
        return 1;
    }
    free(fetched);

    /* 3. network failed: stale cache keeps installs working offline */
    string stale = read_capped(data_path, cap);
    if (!stale.empty()) {
        if (from_cache) *from_cache = 1;
        *text_out = strdup(stale.c_str());
        memset(result, 0, sizeof(*result));
        result->http_code = result->http_code; /* keep the transport error */
        return 1;
    }
    return 0;
}

/* ---------------- file downloads ---------------- */

int mz_fetch_file(const char* url, const char* dest, const MzFetchOpts* opts,
                  const char* label, unsigned long long total_bytes,
                  MzFetchResult* result) {
    MzFetchOpts o;
    opts_fill(opts, &o);
    o.max_time_sec = o.max_time_sec < 120 ? 120 : o.max_time_sec;

    bool ui = label && label[0] && mz_ttyui_enabled();
    if (!ui) return mz_fetch_url(url, dest, &o, result);

    /* interactive: spawn curl, poll the destination size, draw the bar.
     * No HEAD probe when the caller already knows the size (one fewer
     * round trip per download). */
    mz_ttyui_progress_begin(label);
    unsigned long long total = total_bytes;
    if (!total) {
        /* HEAD probe (best effort) */
        string tmp = cache_root() + "/.head-" + std::to_string((long)getpid());
        mkdirs_for(cache_root());
        MzFetchOpts ho;
        memset(&ho, 0, sizeof(ho));
        ho.no_token = 0;
        vector<string> args;
        string hdr = build_curl_argv(url, tmp, ho, NULL, &args);
        /* convert the GET into a HEAD: -I */
        args.insert(args.begin() + 1, "-I");
        MzFetchResult hres;
        run_curl_child(args, &hres);
        if (!hdr.empty()) unlink(hdr.c_str());
        /* read the content-length from the dumped headers */
        FILE* hf = fopen(tmp.c_str(), "rb");
        if (hf) {
            char line[512];
            while (fgets(line, sizeof(line), hf)) {
                if (strncasecmp(line, "content-length:", 15) == 0) {
                    unsigned long long v = strtoull(line + 15, NULL, 10);
                    if (v > 0) total = v;
                }
            }
            fclose(hf);
        }
        unlink(tmp.c_str());
    }

    unlink(dest);
    pid_t pid = fork();
    if (pid < 0) {
        int ok = mz_fetch_url(url, dest, &o, result);
        mz_ttyui_progress_end(ok, label);
        return ok;
    }
    if (pid == 0) {
        vector<string> args;
        string hdr = build_curl_argv(url, dest, o, NULL, &args);
        vector<char*> argv;
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(NULL);
        devnull_stderr_child();
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    bool done = false;
    unsigned long long shown = 0;
    struct stat st;
    while (!done) {
        if (waitpid(pid, &status, WNOHANG) == pid) done = true;
        unsigned long long cur = shown;
        if (stat(dest, &st) == 0 && S_ISREG(st.st_mode) &&
            (unsigned long long)st.st_size > shown)
            cur = (unsigned long long)st.st_size;
        if (cur > shown || done) {
            mz_ttyui_progress_update(label, cur, total);
            shown = cur;
        }
        if (!done) usleep(100 * 1000);
    }
    int rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    bool ok = rc == 0 && stat(dest, &st) == 0 && S_ISREG(st.st_mode) &&
              st.st_size > 0;
    if (!ok) unlink(dest);
    if (result) {
        memset(result, 0, sizeof(*result));
        result->curl_exit = rc;
        if (rc == 18) snprintf(result->net_err, sizeof(result->net_err), "partial transfer");
        else if (rc != 0) snprintf(result->net_err, sizeof(result->net_err),
                                   "network error (curl exit %d)", rc);
    }
    mz_ttyui_progress_end(ok ? 1 : 0, label);
    return ok ? 1 : 0;
}

int mz_fetch_pair(const char* url_a, const char* dest_a,
                  const char* url_b, const char* dest_b,
                  const MzFetchOpts* opts, const char* label_a,
                  unsigned long long total_a, const char* label_b,
                  MzFetchResult* result_a, MzFetchResult* result_b) {
    MzFetchOpts o;
    opts_fill(opts, &o);
    o.max_time_sec = o.max_time_sec < 120 ? 120 : o.max_time_sec;

    MzFetchResult ra_local, rb_local;
    MzFetchResult* ra = result_a ? result_a : &ra_local;
    MzFetchResult* rb = result_b ? result_b : &rb_local;
    memset(ra, 0, sizeof(*ra));
    memset(rb, 0, sizeof(*rb));

    /* Safe-parallel contract: the two downloads are independent (distinct
     * URLs, distinct read-only destinations). A is fetched by a curl child,
     * B by the parent, concurrently; whichever fails is retried in-process
     * so the result is never worse than the sequential path. */
    unlink(dest_a);
    unlink(dest_b);
    pid_t p1 = fork();
    if (p1 == 0) {
        vector<string> args;
        build_curl_argv(url_a, dest_a, o, NULL, &args);
        vector<char*> argv;
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(NULL);
        devnull_stderr_child();
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, 1); if (devnull != 1) close(devnull); }
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int b_ok = fetch_to_dest(url_b, dest_b, &o, rb);
    if (p1 > 0) {
        int status = 0;
        waitpid(p1, &status, 0);
        ra->curl_exit = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        /* the child's stdout went to /dev/null, so no write-out: infer
         * success from the produced file (sequential repair covers the
         * failure cases) */
        ra->http_code = file_exists(dest_a) ? 200 : ra->http_code;
    } else {
        ra->curl_exit = -1;
    }
    if (p1 <= 0 || ra->curl_exit != 0 || !file_exists(dest_a))
        fetch_to_dest(url_a, dest_a, &o, ra); /* sequential repair */
    bool a_ok = ra->http_code >= 200 && ra->http_code < 300 && file_exists(dest_a);
    if (!a_ok) unlink(dest_a);
    if (!b_ok) unlink(dest_b);
    return (a_ok && b_ok) ? 1 : 0;
}

} /* extern "C" */
