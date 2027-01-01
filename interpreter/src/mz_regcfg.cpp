/*
 * mz_regcfg.cpp — dynamic MZLib registry configuration (see mz_regcfg.h
 * for the contract and resolution order).
 *
 * Parsing uses the same small purpose-built scanner style as mz_mzlib.cpp
 * (fixed buffers, no JSON library, unknown fields ignored, truncated
 * values clipped, never overrun).
 */
#define _POSIX_C_SOURCE 200809L
#include "mz_regcfg.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <ctime>

#include <sys/stat.h>
#include <sys/types.h>

#include "mz_fetch.h"

using std::string;

namespace {

/* ------------------------------------------------------------------ */
/* tiny JSON field scanners (same style as mz_mzlib.cpp)               */
/* ------------------------------------------------------------------ */

string json_string_field(const string& obj, const char* key, size_t from,
                         size_t end) {
    string pat = string("\"") + key + "\"";
    size_t k = obj.find(pat, from);
    if (k == string::npos || k >= end) return "";
    size_t colon = obj.find(':', k + pat.size());
    if (colon == string::npos || colon >= end) return "";
    size_t q1 = obj.find('"', colon + 1);
    if (q1 == string::npos || q1 >= end) return "";
    string val;
    for (size_t i = q1 + 1; i < obj.size() && i < end; i++) {
        char c = obj[i];
        if (c == '\\') {
            if (i + 1 >= obj.size()) break;
            char n = obj[++i];
            switch (n) {
                case '"': val.push_back('"'); break;
                case '\\': val.push_back('\\'); break;
                case '/': val.push_back('/'); break;
                case 'n': val.push_back('\n'); break;
                case 't': val.push_back('\t'); break;
                default: val.push_back(n); break;
            }
            continue;
        }
        if (c == '"') return val;   /* closing quote */
        val.push_back(c);
        if (val.size() > 4096) break; /* cap runaway values */
    }
    return val;
}

long json_int_field(const string& obj, const char* key, size_t from,
                    size_t end, bool* present) {
    if (present) *present = false;
    string pat = string("\"") + key + "\"";
    size_t k = obj.find(pat, from);
    if (k == string::npos || k >= end) return 0;
    size_t colon = obj.find(':', k + pat.size());
    if (colon == string::npos || colon >= end) return 0;
    size_t i = colon + 1;
    while (i < end && (obj[i] == ' ' || obj[i] == '\t')) i++;
    if (i >= end) return 0;
    if (present) *present = true;
    return strtol(obj.c_str() + i, NULL, 10);
}

/* Boolean field: returns -1 when absent or malformed. */
int json_bool_field(const string& obj, const char* key, size_t from,
                    size_t end) {
    string pat = string("\"") + key + "\"";
    size_t k = obj.find(pat, from);
    if (k == string::npos || k >= end) return -1;
    size_t colon = obj.find(':', k + pat.size());
    if (colon == string::npos || colon >= end) return -1;
    size_t i = colon + 1;
    while (i < end && (obj[i] == ' ' || obj[i] == '\t')) i++;
    if (end - i >= 4 && obj.compare(i, 4, "true") == 0) return 1;
    if (end - i >= 5 && obj.compare(i, 5, "false") == 0) return 0;
    return -1;
}

/* Locate the value extent of a top-level object member ("registry") and
 * return the [open, close) range of its braces (false when absent). */
bool json_object_range(const string& text, const char* key, size_t* open,
                       size_t* close) {
    string pat = string("\"") + key + "\"";
    size_t k = text.find(pat);
    if (k == string::npos) return false;
    size_t brace = text.find('{', k + pat.size());
    if (brace == string::npos) return false;
    /* The registry object is flat (no nested objects in schema v1); the
     * first '}' ends it. Depth-1 guard: strings may contain braces but
     * field values we accept (name/url/publisher) never do. */
    size_t endb = text.find('}', brace);
    if (endb == string::npos) return false;
    *open = brace + 1;
    *close = endb;
    return true;
}

string iso_now() {
    char buf[40] = {0};
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    return string(buf);
}

/* mkdir -p for the cache directory (local helper; mz_fetch keeps its
 * own copy internal). */
void regcfg_mkdirs(const string& path) {
    string cur;
    for (size_t i = 0; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            if (i > 0) mkdir(cur.c_str(), 0755);
        }
        cur.push_back(path[i]);
    }
}

/* ------------------------------------------------------------------ */
/* transport trust policy                                              */
/* ------------------------------------------------------------------ */

bool host_label_ok(const string& label) {
    if (label.empty() || label.size() > 63) return false;
    for (size_t i = 0; i < label.size(); i++) {
        char c = label[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return label[0] != '-' && label[label.size() - 1] != '-';
}

bool all_digits_dots(const string& h) {
    for (char c : h)
        if (!((c >= '0' && c <= '9') || c == '.')) return false;
    return true;
}

bool is_private_ipv4(const string& h) {
    if (h.rfind("10.", 0) == 0) return true;
    if (h.rfind("192.168.", 0) == 0) return true;
    if (h.rfind("169.254.", 0) == 0) return true;
    if (h.rfind("127.", 0) == 0) return true;
    if (h.rfind("0.", 0) == 0) return true;
    if (h.rfind("172.", 0) == 0) {
        int second = atoi(h.c_str() + 4);
        if (second >= 16 && second <= 31) return true;
    }
    return false;
}

/* Trusted-host policy for registry package URLs. The registry config may
 * point anywhere, but only at a public https host:
 *   - https scheme, no userinfo, no query/fragment, no explicit port
 *     other than 443/none,
 *   - a dotted DNS hostname (IP literals, single-label, .local,
 *     .internal, loopback and RFC1918 ranges are refused). */
bool trusted_package_url(const string& url, string* why) {
    if (url.empty()) { if (why) *why = "package_url is missing"; return false; }
    if (url.size() > 200) { if (why) *why = "package_url too long"; return false; }
    if (url.rfind("https://", 0) != 0) {
        if (why) *why = url.rfind("http://", 0) == 0
            ? "package_url must use https (got http)"
            : "package_url must start with https://";
        return false;
    }
    if (url.find('@') != string::npos) {
        if (why) *why = "package_url must not contain userinfo ('@')";
        return false;
    }
    string rest = url.substr(8);
    if (rest.find('?') != string::npos || rest.find('#') != string::npos) {
        if (why) *why = "package_url must not contain a query or fragment";
        return false;
    }
    size_t slash = rest.find('/');
    string hostport = slash == string::npos ? rest : rest.substr(0, slash);
    if (hostport.find(':') != string::npos) {
        string port = hostport.substr(hostport.find(':') + 1);
        hostport = hostport.substr(0, hostport.find(':'));
        if (port != "443") {
            if (why) *why = "package_url port must be empty or 443";
            return false;
        }
    }
    if (hostport.find(':') != string::npos || hostport.find('[') != string::npos) {
        if (why) *why = "package_url must be a DNS hostname, not an IP literal";
        return false;
    }
    string host = hostport;
    if (host.size() < 4 || host.size() > 253) {
        if (why) *why = "package_url host length out of range";
        return false;
    }
    if (host.find('.') == string::npos) {
        if (why) *why = "package_url host must be fully qualified";
        return false;
    }
    if (all_digits_dots(host)) {
        if (why) *why = "package_url must not be an IPv4 literal";
        return false;
    }
    if (is_private_ipv4(host)) {
        if (why) *why = "package_url host is a private/loopback range";
        return false;
    }
    for (const string& bad : { string("localhost"), string(".local"),
                               string(".internal"), string(".test"),
                               string(".example"), string(".invalid") }) {
        if (bad[0] == '.') {
            if (host.size() > bad.size() &&
                host.compare(host.size() - bad.size(), bad.size(), bad) == 0) {
                if (why) *why = "package_url host uses a reserved suffix (" + bad + ")";
                return false;
            }
        } else if (host == bad) {
            if (why) *why = "package_url host is not allowed (" + bad + ")";
            return false;
        }
    }
    size_t start = 0;
    while (start <= host.size()) {
        size_t dot = host.find('.', start);
        string label = dot == string::npos
            ? host.substr(start) : host.substr(start, dot - start);
        if (!host_label_ok(label)) {
            if (why) *why = "package_url host has an invalid label";
            return false;
        }
        if (dot == string::npos) break;
        start = dot + 1;
        if (start == host.size()) { /* trailing dot */
            if (why) *why = "package_url host has a trailing dot";
            return false;
        }
    }
    return true;
}

bool valid_publisher(const string& p) {
    if (p.empty() || p.size() > 100) return false;
    for (char c : p) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* process-wide resolved state                                         */
/* ------------------------------------------------------------------ */

struct RegState {
    bool resolved = false;
    bool loaded = false;          /* validated config in effect           */
    bool from_cache = false;
    int schema_version = 0;
    string name = "MZLib";
    string base = "https://mzlib.vercel.app";  /* built-in legacy default */
    string publisher = "crossberry-in";
    bool enabled = true;
    string source = "built-in default (legacy)";
    string fetched_at = "";
    string last_error = "";
    string cache_used_path = "";
};

RegState& state() {
    static RegState s;
    return s;
}

string mozhi_home_dir() {
    const char* mh = getenv("MOZHI_HOME");
    if (mh && mh[0]) return string(mh);
    const char* home = getenv("HOME");
    return home ? string(home) + "/.mozhi" : string("/tmp/.mozhi-home");
}

string validated_cache_path() {
    return mozhi_home_dir() + "/cache/registry-config-validated.json";
}

string bootstrap_url() {
    const char* u = getenv("MOZHI_REGISTRY_CONFIG_URL");
    if (u && u[0]) return string(u);
    /* Stable bootstrap anchor: the version-controlled registry document
     * in the mz-docs repository. This URL is the config source — the
     * MZLib API domain itself always comes from the config document. */
    return "https://raw.githubusercontent.com/crossberry-in/mz-docs/main/registry.json";
}

long config_ttl() {
    const char* t = getenv("MOZHI_REGISTRY_TTL");
    if (t && t[0]) {
        long v = strtol(t, NULL, 10);
        if (v >= -1) return v;
    }
    return 3600;
}

/* Apply a validated config document to the process state. */
void apply_config(const MzRegConfig& cfg, bool from_cache) {
    RegState& s = state();
    s.loaded = cfg.loaded;
    s.from_cache = from_cache;
    s.schema_version = cfg.schema_version;
    s.name = cfg.name[0] ? cfg.name : "MZLib";
    s.base = cfg.package_url;
    while (s.base.size() && s.base[s.base.size() - 1] == '/') s.base.pop_back();
    s.publisher = cfg.default_publisher[0] ? cfg.default_publisher : "crossberry-in";
    s.enabled = cfg.enabled != 0;
    s.source = cfg.source;
    s.fetched_at = cfg.fetched_at;
}

/* Read + validate the last-known-good cache file. Returns 1 when usable. */
bool load_validated_cache(MzRegConfig* out, string* why) {
    string path = validated_cache_path();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { if (why) *why = "no last-known-good cache at " + path; return false; }
    string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        text.append(buf, n);
        if (text.size() > 1024 * 1024) break;  /* bounded */
    }
    fclose(f);
    char err[256] = {0};
    if (!mz_regcfg_validate(text.c_str(), out, err, sizeof(err))) {
        if (why) *why = string("cached config invalid: ") + err;
        return false;
    }
    snprintf(out->source, sizeof(out->source), "last-known-good cache: %s",
             path.c_str());
    return true;
}

} /* namespace */

extern "C" {

int mz_regcfg_validate(const char* text, MzRegConfig* out,
                       char* errbuf, size_t errlen) {
    MzRegConfig local;
    MzRegConfig* cfg = out ? out : &local;
    memset(cfg, 0, sizeof(*cfg));
    if (!text || !text[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "empty document");
        return 0;
    }
    if (strlen(text) > 1024 * 1024) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "document too large");
        return 0;
    }
    string doc(text);
    /* schema_version must be exactly 1 at the top level. */
    bool present = false;
    long sv = json_int_field(doc, "schema_version", 0, doc.size(), &present);
    if (!present) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing schema_version");
        return 0;
    }
    if (sv != 1) {
        if (errbuf && errlen)
            snprintf(errbuf, errlen,
                     "unsupported schema_version %ld (this client implements 1)", sv);
        return 0;
    }
    cfg->schema_version = (int)sv;
    size_t o = 0, c = 0;
    if (!json_object_range(doc, "registry", &o, &c)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing registry object");
        return 0;
    }
    string name = json_string_field(doc, "name", o, c);
    if (name.empty() || name.size() >= sizeof(cfg->name)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "registry.name missing or too long");
        return 0;
    }
    string url = json_string_field(doc, "package_url", o, c);
    string why;
    if (!trusted_package_url(url, &why)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "%s", why.c_str());
        return 0;
    }
    int en = json_bool_field(doc, "enabled", o, c);
    if (en < 0) en = 1;                    /* default enabled */
    string pub = json_string_field(doc, "default_publisher", o, c);
    if (!pub.empty() && !valid_publisher(pub)) {
        if (errbuf && errlen)
            snprintf(errbuf, errlen, "registry.default_publisher has invalid characters");
        return 0;
    }
    snprintf(cfg->name, sizeof(cfg->name), "%s", name.c_str());
    snprintf(cfg->package_url, sizeof(cfg->package_url), "%s", url.c_str());
    snprintf(cfg->default_publisher, sizeof(cfg->default_publisher), "%s",
             pub.c_str());
    cfg->enabled = en;
    cfg->loaded = 1;
    if (errbuf && errlen) errbuf[0] = 0;
    return 1;
}

int mz_regcfg_resolve(char* errbuf, size_t errlen) {
    RegState& s = state();
    if (s.resolved) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "%s", s.last_error.c_str());
        }
        return s.loaded ? 1 : 0;
    }
    s.resolved = true;
    s.last_error.clear();

    string url = bootstrap_url();
    char* text = NULL;
    int from_http_cache = 0;
    MzFetchResult res;
    memset(&res, 0, sizeof(res));
    int got = mz_fetch_cached(url.c_str(), "registry-config", config_ttl(),
                              256 * 1024, "application/json", &text,
                              &from_http_cache, &res);
    MzRegConfig cfg;
    char verr[256] = {0};
    if (got && text && text[0]) {
        if (mz_regcfg_validate(text, &cfg, verr, sizeof(verr))) {
            /* live (or http-cache-fresh) config accepted */
            snprintf(cfg.source, sizeof(cfg.source), "%s%s", url.c_str(),
                     from_http_cache ? " (cached copy)" : "");
            snprintf(cfg.fetched_at, sizeof(cfg.fetched_at), "%s",
                     iso_now().c_str());
            apply_config(cfg, from_http_cache != 0);
            s.cache_used_path.clear();
            /* Persist as last-known-good only when the source was the
             * network; a fresh http-cache hit revalidates without
             * rewriting. Writes are atomic-ish (tmp + rename). */
            if (from_http_cache == 0) {
                string path = validated_cache_path();
                regcfg_mkdirs(path.substr(0, path.rfind('/')));
                string tmp = path + ".tmp";
                FILE* f = fopen(tmp.c_str(), "wb");
                if (f) {
                    fputs(text, f);
                    fclose(f);
                    rename(tmp.c_str(), path.c_str());
                }
            }
            free(text);
            if (errbuf && errlen) errbuf[0] = 0;
            return 1;
        }
        /* fetched but invalid: fall through to the last-known-good cache */
        s.last_error = string("registry config rejected: ") + verr;
        free(text);
    } else if (!got) {
        s.last_error = string("registry config unreachable (") +
            (res.net_err[0] ? res.net_err : "no response") + ")";
    }

    MzRegConfig cached;
    string cwhy;
    if (load_validated_cache(&cached, &cwhy)) {
        apply_config(cached, true);
        s.cache_used_path = validated_cache_path();
        if (!s.last_error.empty())
            s.last_error += "; " + s.last_error;
        s.last_error += " — using last-known-good config from " +
                        validated_cache_path();
        if (errbuf && errlen)
            snprintf(errbuf, errlen, "%s", s.last_error.c_str());
        return 1;
    }
    /* Nothing valid anywhere: built-in legacy default keeps existing
     * behavior (backward compatibility), reported as not-loaded. */
    if (!s.last_error.empty())
        s.last_error += "; " + cwhy;
    s.loaded = false;
    s.from_cache = false;
    s.schema_version = 0;
    s.name = "MZLib";
    s.base = "https://mzlib.vercel.app";
    s.publisher = "crossberry-in";
    s.enabled = true;
    s.source = "built-in default (legacy fallback)";
    s.fetched_at = "";
    if (errbuf && errlen)
        snprintf(errbuf, errlen, "%s", s.last_error.c_str());
    return 0;
}

int mz_regcfg_refresh(char* errbuf, size_t errlen) {
    RegState& s = state();
    s.resolved = false;                    /* force re-resolution */
    long saved_ttl = 0;
    const char* t = getenv("MOZHI_REGISTRY_TTL");
    string saved;
    if (t && t[0]) saved = t;
    /* A refresh must bypass the fresh-http-cache window: setenv the TTL
     * to -1 for this resolution, then restore. */
    setenv("MOZHI_REGISTRY_TTL", "-1", 1);
    char rerr[512] = {0};
    int rc = mz_regcfg_resolve(rerr, sizeof(rerr));
    if (saved.empty()) unsetenv("MOZHI_REGISTRY_TTL");
    else setenv("MOZHI_REGISTRY_TTL", saved.c_str(), 1);
    (void)saved_ttl;
    if (errbuf && errlen) snprintf(errbuf, errlen, "%s", rerr);
    return rc;
}

void mz_regcfg_snapshot(MzRegConfig* out) {
    if (!out) return;
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    memset(out, 0, sizeof(*out));
    out->loaded = s.loaded ? 1 : 0;
    out->from_cache = s.from_cache ? 1 : 0;
    out->schema_version = s.schema_version;
    snprintf(out->name, sizeof(out->name), "%s", s.name.c_str());
    snprintf(out->package_url, sizeof(out->package_url), "%s", s.base.c_str());
    snprintf(out->default_publisher, sizeof(out->default_publisher), "%s",
             s.publisher.c_str());
    out->enabled = s.enabled ? 1 : 0;
    snprintf(out->source, sizeof(out->source), "%s", s.source.c_str());
    snprintf(out->fetched_at, sizeof(out->fetched_at), "%s",
             s.fetched_at.c_str());
}

const char* mz_regcfg_base_url(void) {
    /* Hermetic-test override keeps its existing, documented contract. */
    const char* e = getenv("MOZHI_MZLIB_URL");
    if (e && e[0]) {
        static string envbase;
        envbase = string(e);
        while (envbase.size() && envbase[envbase.size() - 1] == '/')
            envbase.pop_back();
        return envbase.c_str();
    }
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    static string out;
    out = s.base;
    while (out.size() && out[out.size() - 1] == '/') out.pop_back();
    return out.c_str();
}

const char* mz_regcfg_publisher(void) {
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    static string out;
    out = s.publisher;
    return out.c_str();
}

const char* mz_regcfg_name(void) {
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    static string out;
    out = s.name;
    return out.c_str();
}

const char* mz_regcfg_source(void) {
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    static string out;
    out = s.source;
    return out.c_str();
}

const char* mz_regcfg_fetched_at(void) {
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    static string out;
    out = s.fetched_at;
    return out.c_str();
}

int mz_regcfg_enabled(void) {
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    return s.enabled ? 1 : 0;
}

int mz_regcfg_schema_version(void) {
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    return s.schema_version;
}

int mz_regcfg_from_cache(void) {
    RegState& s = state();
    if (!s.resolved) mz_regcfg_resolve(NULL, 0);
    return s.from_cache ? 1 : 0;
}

const char* mz_regcfg_cache_path(void) {
    static string out;
    out = validated_cache_path();
    return out.c_str();
}

} /* extern "C" */
