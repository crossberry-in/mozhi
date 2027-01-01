/*
 * mz_mzlib.cpp — MZLib registry client (see mz_mzlib.h for the contract).
 *
 * The registry responses are plain JSON with the documented envelope.
 * Parsing uses a small purpose-built scanner (fixed buffers, no JSON
 * library) restricted to the documented schema; unknown fields are
 * ignored and truncated values are clipped, never overrun.
 */
#define _POSIX_C_SOURCE 200809L
#include "mz_mzlib.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "mz_fetch.h"
#include "mz_regcfg.h"

using std::string;

namespace {

/* Percent-encode a query/path component (RFC 3986 unreserved + safe). */
string url_encode(const string& s) {
    static const char* hex = "0123456789ABCDEF";
    string out;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

/* Find `"key"` at object level and capture the following JSON string
 * value. Returns "" when absent. `from` is the scan start; the search
 * does not cross the object end pointer `end`. */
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

/* Capture a small integer field (bool true -> 1, false -> 0). */
int json_int_field(const string& obj, const char* key, size_t from,
                   size_t end) {
    string pat = string("\"") + key + "\"";
    size_t k = obj.find(pat, from);
    if (k == string::npos || k >= end) return 0;
    size_t colon = obj.find(':', k + pat.size());
    if (colon == string::npos || colon >= end) return 0;
    size_t i = colon + 1;
    while (i < end && (obj[i] == ' ' || obj[i] == '\t')) i++;
    if (i < end && obj.compare(i, 4, "true") == 0) return 1;
    if (i < end && obj.compare(i, 5, "false") == 0) return 0;
    return (int)strtol(obj.c_str() + i, NULL, 10);
}

/* Capture a string-array field (e.g. platforms) into fixed char rows. */
void json_string_array_field(const string& obj, const char* key, size_t from,
                             size_t end, char (*out)[64], int max_items) {
    string pat = string("\"") + key + "\"";
    size_t k = obj.find(pat, from);
    if (k == string::npos || k >= end) return;
    size_t colon = obj.find(':', k + pat.size());
    if (colon == string::npos || colon >= end) return;
    size_t open = obj.find('[', colon + 1);
    if (open == string::npos || open >= end) return;
    size_t close = obj.find(']', open + 1);
    if (close == string::npos) return;
    int n = 0;
    size_t i = open + 1;
    while (i < close && n < max_items) {
        while (i < close && (obj[i] == ' ' || obj[i] == ',' || obj[i] == '\t')) i++;
        if (i >= close || obj[i] != '"') break;
        size_t q2 = obj.find('"', i + 1);
        if (q2 == string::npos || q2 > close) break;
        snprintf(out[n], 64, "%s", obj.substr(i + 1, q2 - i - 1).c_str());
        n++;
        i = q2 + 1;
    }
}

void fill_package(MzMzlibPackage* p, const string& obj, size_t from,
                  size_t end) {
    memset(p, 0, sizeof(*p));
    p->found = 1;
    string s;
    s = json_string_field(obj, "name", from, end);
    snprintf(p->name, sizeof(p->name), "%s", s.c_str());
    s = json_string_field(obj, "owner", from, end);
    snprintf(p->owner, sizeof(p->owner), "%s", s.c_str());
    s = json_string_field(obj, "fullName", from, end);
    snprintf(p->full_name, sizeof(p->full_name), "%s", s.c_str());
    s = json_string_field(obj, "version", from, end);
    snprintf(p->version, sizeof(p->version), "%s", s.c_str());
    s = json_string_field(obj, "description", from, end);
    snprintf(p->description, sizeof(p->description), "%s", s.c_str());
    s = json_string_field(obj, "install", from, end);
    snprintf(p->install, sizeof(p->install), "%s", s.c_str());
    s = json_string_field(obj, "manifestFile", from, end);
    snprintf(p->manifest_file, sizeof(p->manifest_file), "%s", s.c_str());
    s = json_string_field(obj, "category", from, end);
    snprintf(p->category, sizeof(p->category), "%s", s.c_str());
    p->verified = json_int_field(obj, "verified", from, end);
    p->binary_only = json_int_field(obj, "binaryOnlyMZX", from, end);
    p->abi = json_int_field(obj, "abi", from, end);
    json_string_array_field(obj, "platforms", from, end, p->platforms, 8);
    /* platforms is char[8][64]: count filled slots */
    p->platform_count = 0;
    for (int i = 0; i < 8; i++) {
        if (p->platforms[i][0]) p->platform_count = i + 1;
    }
}

/* Find the matching close bracket/brace for the bracket at `pos`,
 * skipping JSON string contents (the documented package schema carries
 * arrays — e.g. "files":[] — whose ']' would otherwise terminate a
 * naive scan of the data array early). */
size_t match_bracket(const string& s, size_t pos) {
    int depth = 0;
    bool in_str = false;
    for (size_t i = pos; i < s.size(); i++) {
        char c = s[i];
        if (in_str) {
            if (c == '\\') { if (i + 1 < s.size()) i++; continue; }
            if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == '{' || c == '[') depth++;
        else if (c == '}' || c == ']') {
            depth--;
            if (depth == 0) return i;
        }
    }
    return string::npos;
}

/* Split the `data` array of the documented envelope into top-level
 * objects and feed each to fill_package. Handles both the array form
 * (search) and the single-object form (package lookup). */
void fill_from_envelope(const string& text, MzMzlibPackage* out, int max,
                        int* count) {
    if (count) *count = 0;
    size_t data = text.find("\"data\"");
    if (data == string::npos) return;
    size_t open = text.find('[', data);
    size_t brace = text.find('{', data);
    bool is_array = open != string::npos &&
                    (brace == string::npos || open < brace);
    if (!is_array) {
        if (brace == string::npos) return;
        /* single object: match its closing brace */
        size_t end = match_bracket(text, brace);
        if (end == string::npos) return;
        fill_package(&out[0], text, brace, end + 1);
        if (count) *count = out[0].found ? 1 : 0;
        return;
    }
    size_t close = match_bracket(text, open);
    if (close == string::npos) close = text.size();
    size_t i = open + 1;
    int n = 0;
    while (i < close && n < max) {
        size_t obj = text.find('{', i);
        if (obj == string::npos || obj >= close) break;
        size_t end = match_bracket(text, obj);
        if (end == string::npos) break;
        fill_package(&out[n], text, obj, end + 1);
        if (out[n].found && out[n].name[0]) n++;
        i = end + 1;
    }
    if (count) *count = n;
}

/* Tolerant envelope check: "success" followed by optional whitespace
 * and true/false (the production registry emits compact JSON, but the
 * parser must not depend on that). */
bool envelope_success(const string& body, bool want) {
    size_t k = body.find("\"success\"");
    if (k == string::npos) return false;
    size_t i = body.find(':', k + 9);
    if (i == string::npos) return false;
    i++;
    while (i < body.size() && (body[i] == ' ' || body[i] == '\t')) i++;
    if (want) return body.compare(i, 4, "true") == 0;
    return body.compare(i, 5, "false") == 0;
}

} /* namespace */

extern "C" {

const char* mz_mzlib_base(void) {
    /* Dynamic registry configuration (mz-docs registry.json): the API
     * domain always comes from the validated config — never hardcoded
     * into package operations. The MOZHI_MZLIB_URL override keeps its
     * documented hermetic-test contract and wins over everything. */
    return mz_regcfg_base_url();
}

int mz_mzlib_health(char* errbuf, size_t errlen) {
    string url = string(mz_mzlib_base()) + "/api/health";
    char* text = NULL;
    MzFetchResult res;
    int ok = mz_fetch_text(url.c_str(), 256 * 1024, "application/json",
                           &text, &res);
    if (!ok) {
        if (errbuf && errlen)
            snprintf(errbuf, errlen, "registry unreachable (%s)",
                     res.net_err[0] ? res.net_err : "no response");
        return 0;
    }
    bool success = envelope_success(text, true);
    free(text);
    if (!success) {
        if (errbuf && errlen)
            snprintf(errbuf, errlen, "registry health check failed");
        return 0;
    }
    return 1;
}

int mz_mzlib_search(const char* query, MzMzlibPackage* out, int max,
                    int* count, char* errbuf, size_t errlen) {
    if (errbuf && errlen) errbuf[0] = 0;
    if (!query || !out || max <= 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid arguments");
        return 0;
    }
    string url = string(mz_mzlib_base()) + "/api/search?q=" +
                 url_encode(query);
    char* text = NULL;
    MzFetchResult res;
    int ok = mz_fetch_text(url.c_str(), 8ull * 1024 * 1024,
                           "application/json", &text, &res);
    if (!ok) {
        if (errbuf && errlen)
            snprintf(errbuf, errlen, "registry unreachable (%s)",
                     res.net_err[0] ? res.net_err : "no response");
        return 0;
    }
    fill_from_envelope(text, out, max, count);
    free(text);
    return 1;
}

int mz_mzlib_package(const char* name, MzMzlibPackage* out,
                     char* errbuf, size_t errlen) {
    if (errbuf && errlen) errbuf[0] = 0;
    if (!name || !name[0] || !out) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid arguments");
        return -1;
    }
    memset(out, 0, sizeof(*out));
    string url = string(mz_mzlib_base()) + "/api/packages/" +
                 url_encode(name);
    char* text = NULL;
    MzFetchResult res;
    int ok = mz_fetch_text(url.c_str(), 1024 * 1024, "application/json",
                           &text, &res);
    if (!ok) {
        if (res.http_code == 404) return 0;   /* clean not-found */
        if (errbuf && errlen)
            snprintf(errbuf, errlen, "registry unreachable (%s)",
                     res.net_err[0] ? res.net_err : "no response");
        return -1;
    }
    string body(text);
    free(text);
    if (envelope_success(body, false))
        return 0;                              /* NOT_FOUND envelope */
    fill_from_envelope(body, out, 1, NULL);
    return out->found ? 1 : 0;
}

int mz_mzlib_name_available(const char* name, MzMzlibPackage* out,
                            char* errbuf, size_t errlen) {
    MzMzlibPackage local;
    MzMzlibPackage* rec = out ? out : &local;
    int rc = mz_mzlib_package(name, rec, errbuf, errlen);
    if (rc == 1) return 0;        /* taken */
    if (rc == 0) return 1;        /* available */
    return -1;                    /* unreachable (errbuf set) */
}

int mz_mzlib_publish(const char* json_body, char** response_text,
                     char* errbuf, size_t errlen) {
    if (errbuf && errlen) errbuf[0] = 0;
    if (response_text) *response_text = NULL;
    if (!json_body || !json_body[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "empty metadata body");
        return 0;
    }
    string url = string(mz_mzlib_base()) + "/api/packages";
    char* text = NULL;
    MzFetchResult res;
    int got = mz_fetch_request("POST", url.c_str(), json_body,
                               strlen(json_body), "application/json",
                               "application/json", 1024 * 1024, &text, &res);
    if (!got) {
        if (errbuf && errlen)
            snprintf(errbuf, errlen, "no response (%s)",
                     res.net_err[0] ? res.net_err : "transport failed");
        return 0;
    }
    if (response_text && text) *response_text = text;
    else free(text);
    return res.http_code;
}

} /* extern "C" */
