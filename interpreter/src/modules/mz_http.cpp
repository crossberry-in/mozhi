/*
 * mz_http.cpp — native `web` (server) and `http` (client) modules.
 *
 * import web
 * let app = web.create()
 * app.get("/", fn(req, res) { return res.html("<h1>Hello</h1>") })
 * app.post("/api/calc", fn(req, res) { return res.json(req.json()) })
 * app.use(fn(req, res, next) { ... ; next() })        # middleware
 * app.static("public")                                 # static file root
 * app.config({ read_timeout: 15, body_limit: 1048576, log: true })
 * app.listen("127.0.0.1", 8080)                        # blocks; Ctrl-C stops
 *
 * import http
 * http.get("http://example.com") -> { ok, status, error, body, headers }
 * http.post(url, body[, headers]) -> { ok, status, error, body, headers }
 * http.request({ url, method, headers, body, timeout, connect_timeout })
 *     -> { ok, status, error, body, headers }
 * Transport failures are recoverable: { ok: false, status: 0, error: "..." }
 * (the program keeps running); non-2xx statuses are ordinary responses.
 *
 * Implementation notes:
 *  - Pure POSIX sockets + pthreads. No external web libraries.
 *  - Thread-per-connection workers; Mozhi handler execution is serialized
 *    behind a global runtime lock (the interpreter is single-threaded).
 *  - Requests: method, path, query string, headers, cookies, route params,
 *    JSON bodies, urlencoded forms. Bodies capped by body_limit (default 1MB).
 *  - Routes: GET/POST/PUT/PATCH/DELETE/OPTIONS/HEAD, ":param" captures,
 *    "*name" wildcards; precedence exact > param > wildcard, then order.
 *  - Static serving from a sandboxed public root with a MIME map.
 *  - Custom 404/500 handlers; production-safe default error pages (no
 *    stack traces or internals leak to clients).
 *  - Graceful shutdown: SIGINT/SIGTERM finish in-flight requests and close.
 *  - Responses are HTTP/1.1 with Connection: close (no keep-alive yet).
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "mz_modules.h"
#include "mz_version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <poll.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/stat.h>
#include <limits.h>

#define DEFAULT_READ_TIMEOUT 15     /* seconds */
#define DEFAULT_BODY_LIMIT (1024 * 1024)
#define MAX_HEADERS 100
#define MAX_HEADER_BYTES (64 * 1024)
#define REQ_BUF_CHUNK 8192

/* ================== data structures ================== */

typedef struct KV { char* k; char* v; } KV;

typedef struct {
    char method[16];
    char path[2048];          /* decoded, query stripped */
    char query_string[2048];
    KV headers[MAX_HEADERS];
    int header_count;
    KV params[32];            /* route params */
    int param_count;
    char client_ip[64];
    char* body;
    size_t body_len;
} HttpRequestState;

typedef struct {
    int status;
    KV headers[MAX_HEADERS];
    int header_count;
    char content_type[128];
    char* body;
    size_t body_len;
    int has_body;
} ResponseState;

typedef struct {
    HttpRequestState req;
    ResponseState res;
} ConnCtx;

typedef struct {
    char method[16];
    char pattern[512];
    Object* handler;          /* OBJ_FUNCTION */
} Route;

typedef struct HttpServer {
    int listen_fd;
    volatile int running;
    volatile int want_shutdown;
    char host[128];
    int port;
    Route* routes;
    int route_count;
    int route_cap;
    Object** middleware;
    int mw_count;
    int mw_cap;
    Object* not_found_handler;   /* fn(req, res) */
    Object* error_handler;       /* fn(req, res, err) */
    char public_root[PATH_MAX];
    int has_public;
    char views_root[PATH_MAX];
    int has_views;
    int read_timeout;
    long body_limit;
    int log_requests;
    volatile int active_conns;
} HttpServer;

static volatile int g_sig_shutdown = 0;
static void http_on_signal(int sig) { (void)sig; g_sig_shutdown = 1; }
static void http_install_signals(void) {
    signal(SIGINT, http_on_signal);
    signal(SIGTERM, http_on_signal);
    signal(SIGPIPE, SIG_IGN);
}

/* ================== small helpers ================== */

static char* xstrdup(const char* s) { return s ? strdup(s) : NULL; }

static void kv_add(KV* arr, int* count, int max, const char* k, const char* v) {
    if (*count >= max) return;
    arr[*count].k = xstrdup(k);
    arr[*count].v = xstrdup(v);
    (*count)++;
    (void)0;
}

static void kv_free_all(KV* arr, int count) {
    for (int i = 0; i < count; i++) { free(arr[i].k); free(arr[i].v); }
}

static const char* kv_find(KV* arr, int count, const char* key) {
    for (int i = 0; i < count; i++) {
        if (strcasecmp(arr[i].k, key) == 0) return arr[i].v;
    }
    return NULL;
}

static void conn_reset(ConnCtx* c) {
    memset(c, 0, sizeof(ConnCtx));
}

static void conn_free(ConnCtx* c) {
    kv_free_all(c->req.headers, c->req.header_count);
    kv_free_all(c->req.params, c->req.param_count);
    free(c->req.body);
    kv_free_all(c->res.headers, c->res.header_count);
    free(c->res.body);
}

static void res_set_header(ResponseState* res, const char* k, const char* v) {
    for (int i = 0; i < res->header_count; i++) {
        if (strcasecmp(res->headers[i].k, k) == 0) {
            free(res->headers[i].v);
            res->headers[i].v = xstrdup(v);
            return;
        }
    }
    kv_add(res->headers, &res->header_count, MAX_HEADERS, k, v);
}

static void res_append(ResponseState* res, const char* s) {
    size_t n = strlen(s);
    res->body = static_cast<char*>(realloc(res->body, res->body_len + n + 1));
    memcpy(res->body + res->body_len, s, n);
    res->body_len += n;
    res->body[res->body_len] = 0;
    res->has_body = 1;
}

static const char* status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 422: return "Unprocessable Entity";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 503: return "Service Unavailable";
        default: return "OK";
    }
}

static const char* mime_type(const char* path) {
    const char* ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    ext++;
    if (strcasecmp(ext, "html") == 0 || strcasecmp(ext, "htm") == 0) return "text/html; charset=utf-8";
    if (strcasecmp(ext, "css") == 0) return "text/css; charset=utf-8";
    if (strcasecmp(ext, "js") == 0 || strcasecmp(ext, "mjs") == 0) return "application/javascript; charset=utf-8";
    if (strcasecmp(ext, "json") == 0) return "application/json; charset=utf-8";
    if (strcasecmp(ext, "png") == 0) return "image/png";
    if (strcasecmp(ext, "jpg") == 0 || strcasecmp(ext, "jpeg") == 0) return "image/jpeg";
    if (strcasecmp(ext, "gif") == 0) return "image/gif";
    if (strcasecmp(ext, "svg") == 0) return "image/svg+xml";
    if (strcasecmp(ext, "ico") == 0) return "image/x-icon";
    if (strcasecmp(ext, "webp") == 0) return "image/webp";
    if (strcasecmp(ext, "woff") == 0) return "font/woff";
    if (strcasecmp(ext, "woff2") == 0) return "font/woff2";
    if (strcasecmp(ext, "ttf") == 0) return "font/ttf";
    if (strcasecmp(ext, "txt") == 0 || strcasecmp(ext, "md") == 0) return "text/plain; charset=utf-8";
    if (strcasecmp(ext, "pdf") == 0) return "application/pdf";
    if (strcasecmp(ext, "xml") == 0) return "application/xml";
    if (strcasecmp(ext, "wasm") == 0) return "application/wasm";
    if (strcasecmp(ext, "map") == 0) return "application/json";
    return "application/octet-stream";
}

/* ================== request parsing ================== */

static int recv_line(int fd, char* buf, size_t bufsize, size_t* consumed,
                     const struct timespec* deadline) {
    size_t i = 0;

    while (i < bufsize - 1) {
        if (*consumed >= MAX_HEADER_BYTES) return 0;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long long left_ms = ((long long)deadline->tv_sec - (long long)now.tv_sec) * 1000LL
                          + ((long long)deadline->tv_nsec - (long long)now.tv_nsec) / 1000000LL;
        if (left_ms <= 0) return 0;
        struct pollfd pfd = { fd, POLLIN, 0 };
        int ready = poll(&pfd, 1, left_ms > INT_MAX ? INT_MAX : (int)left_ms);
        if (ready <= 0 || !(pfd.revents & (POLLIN | POLLHUP))) return 0;

        char ch;
        ssize_t n = recv(fd, &ch, 1, 0);
        if (n <= 0) return 0;
        (*consumed)++;
        if (ch == '\n') {
            if (i > 0 && buf[i - 1] == '\r') i--;
            buf[i] = 0;
            return 1;
        }
        buf[i++] = ch;
    }
    /* Oversized lines are invalid; never silently accept a truncated header. */
    buf[0] = 0;
    return 0;
}

/* Parse "GET /path?query HTTP/1.1" */
static int parse_request_head(int fd, HttpRequestState* req, int timeout_sec) {
    char line[8192];
    size_t consumed = 0;
    struct timespec header_deadline;
    clock_gettime(CLOCK_MONOTONIC, &header_deadline);
    header_deadline.tv_sec += timeout_sec > 0 ? timeout_sec : DEFAULT_READ_TIMEOUT;
    if (!recv_line(fd, line, sizeof(line), &consumed, &header_deadline)) return 0;
    if (!line[0]) return 0;

    char raw_target[4096] = {0};
    char version[32] = {0};
    int parts = sscanf(line, "%15s %4095s %31s", req->method, raw_target, version);
    if (parts < 2) return 0;
    for (char* p = req->method; *p; p++) *p = (char)toupper((unsigned char)*p);

    /* split query string */
    char* qmark = strchr(raw_target, '?');
    if (qmark) {
        size_t qlen = strlen(qmark + 1);
        if (qlen >= sizeof(req->query_string)) qlen = sizeof(req->query_string) - 1;
        memcpy(req->query_string, qmark + 1, qlen);
        req->query_string[qlen] = 0;
        *qmark = 0;
    }
    char* decoded_path = mz_url_decode(raw_target, 0);
    snprintf(req->path, sizeof(req->path), "%s", decoded_path);
    free(decoded_path);

    /* headers */
    while (1) {
        if (!recv_line(fd, line, sizeof(line), &consumed, &header_deadline)) return 0;
        if (!line[0]) break;
        char* colon = strchr(line, ':');
        if (!colon) continue;
        *colon = 0;
        char* value = colon + 1;
        while (*value == ' ' || *value == '\t') value++;
        if (req->header_count < MAX_HEADERS) {
            kv_add(req->headers, &req->header_count, MAX_HEADERS, line, value);
        }
    }
    return 1;
}

/* Parse query string into params */
static void parse_query_params(HttpRequestState* req, KV* out, int* out_count, int max) {
    *out_count = 0;
    char* qs = strdup(req->query_string);
    char* save = NULL;
    for (char* pair = strtok_r(qs, "&", &save); pair; pair = strtok_r(NULL, "&", &save)) {
        char* eq = strchr(pair, '=');
        const char* key;
        const char* val;
        if (eq) { *eq = 0; key = pair; val = eq + 1; }
        else { key = pair; val = ""; }
        char* dk = mz_url_decode(key, 1);
        char* dv = mz_url_decode(val, 1);
        kv_add(out, out_count, max, dk, dv);
        free(dk); free(dv);
    }
    free(qs);
}

/* ================== routing ================== */

/* Match a path against a pattern. Fills params. Returns specificity
 * (higher = more specific) or -1 when no match. */
static long route_match(const char* pattern, const char* path, KV* params, int* param_count) {
    char pat[512];
    char pth[2048];
    snprintf(pat, sizeof(pat), "%s", pattern);
    snprintf(pth, sizeof(pth), "%s", path);

    char* pat_segs[64];
    int pat_n = 0;
    char* pth_segs[128];
    int pth_n = 0;

    char* save1 = NULL;
    for (char* s = strtok_r(pat, "/", &save1); s && pat_n < 64; s = strtok_r(NULL, "/", &save1)) {
        pat_segs[pat_n++] = s;
    }
    char* save2 = NULL;
    for (char* s = strtok_r(pth, "/", &save2); s && pth_n < 128; s = strtok_r(NULL, "/", &save2)) {
        pth_segs[pth_n++] = s;
    }

    long score = 0;
    *param_count = 0;
    int pi = 0;
    for (int i = 0; i < pat_n; i++) {
        const char* ps = pat_segs[i];
        if (ps[0] == '*') {
            /* wildcard consumes the rest */
            if (ps[1] && *param_count < 32) {
                /* join remaining path as the param value */
                char rest[1024] = {0};
                size_t off = 0;
                for (int j = i; j < pth_n; j++) {
                    size_t slen = strlen(pth_segs[j]);
                    if (off + slen + 2 >= sizeof(rest)) break;
                    if (j > i) rest[off++] = '/';
                    memcpy(rest + off, pth_segs[j], slen);
                    off += slen;
                }
                rest[off] = 0;
                params[*param_count].k = xstrdup(ps + 1);
                params[*param_count].v = xstrdup(rest);
                (*param_count)++;
            }
            score += 0;
            return score + (long)(pth_n - i) * 0;
        }
        if (pi >= pth_n) return -1;
        if (ps[0] == ':') {
            if (*param_count < 32) {
                params[*param_count].k = xstrdup(ps + 1);
                params[*param_count].v = xstrdup(pth_segs[pi]);
                (*param_count)++;
            }
            score += 1;
        } else {
            if (strcmp(ps, pth_segs[pi]) != 0) return -1;
            score += 2;
        }
        pi++;
    }
    if (pi != pth_n) return -1;
    return score;
}

static Route* find_route(HttpServer* srv, const char* method, const char* path, KV* params, int* param_count) {
    Route* best = NULL;
    long best_score = -1;
    KV best_params[32];
    int best_param_count = 0;

    for (int i = 0; i < srv->route_count; i++) {
        Route* r = &srv->routes[i];
        if (strcmp(r->method, method) != 0) {
            /* HEAD falls back to GET handlers */
            if (!(strcmp(method, "HEAD") == 0 && strcmp(r->method, "GET") == 0)) continue;
        }
        KV tmp_params[32];
        int tmp_count = 0;
        long score = route_match(r->pattern, path, tmp_params, &tmp_count);
        if (score >= 0 && score > best_score) {
            best = r;
            best_score = score;
            for (int k = 0; k < tmp_count; k++) { best_params[k] = tmp_params[k]; }
            best_param_count = tmp_count;
        } else {
            kv_free_all(tmp_params, tmp_count);
        }
    }
    if (best) {
        for (int k = 0; k < best_param_count; k++) { params[k] = best_params[k]; }
        *param_count = best_param_count;
    }
    return best;
}

static void default_not_found(ConnCtx* conn);
static void default_server_error(ConnCtx* conn);

/* ================== native req/res objects ================== */

namespace { extern const NativeDef g_req_def; }
namespace { extern const NativeDef g_res_def; }

static HttpRequestState* req_self(Object* args) {
    if (mz_argc(args) < 1) return NULL;
    Object* self = args->as.array.elements[0];
    if (!self || self->type != OBJ_NATIVE || self->as.native.def != &g_req_def) return NULL;
    return (HttpRequestState*)self->as.native.payload;
}

static ResponseState* res_self(Object* args) {
    if (mz_argc(args) < 1) return NULL;
    Object* self = args->as.array.elements[0];
    if (!self || self->type != OBJ_NATIVE || self->as.native.def != &g_res_def) return NULL;
    return (ResponseState*)self->as.native.payload;
}

/* Convert a KV list to a Mozhi map */
static Object* kv_to_map(KV* arr, int count) {
    Object* m = object_map_new();
    for (int i = 0; i < count; i++) {
        map_set(m, arr[i].k, object_string_new(arr[i].v));
    }
    return m;
}

/* ---- request methods ---- */

static Object* req_json(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: json must be called on a request object");
    if (!req->body || req->body_len == 0) return mz_errorf("req.json: request has no body");
    return mz_json_parse(req->body);
}

static Object* req_body(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: body must be called on a request object");
    return object_string_new(req->body ? req->body : "");
}

static Object* req_header(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: header must be called on a request object");
    const char* name = mz_arg_string(args, 1);
    if (!name) return mz_errorf("req.header(name): name must be a string");
    const char* v = kv_find(req->headers, req->header_count, name);
    return v ? object_string_new(v) : object_null_new();
}

static Object* req_headers_all(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: headers must be called on a request object");
    return kv_to_map(req->headers, req->header_count);
}

static Object* req_param(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: param must be called on a request object");
    const char* name = mz_arg_string(args, 1);
    if (!name) return mz_errorf("req.param(name): name must be a string");
    const char* v = kv_find(req->params, req->param_count, name);
    return v ? object_string_new(v) : object_null_new();
}

static Object* req_query(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: query must be called on a request object");
    if (mz_argc(args) >= 2) {
        const char* name = mz_arg_string(args, 1);
        if (!name) return mz_errorf("req.query(name): name must be a string");
        KV params[32];
        int count = 0;
        parse_query_params(req, params, &count, 32);
        const char* v = kv_find(params, count, name);
        Object* out = v ? object_string_new(v) : object_null_new();
        kv_free_all(params, count);
        return out;
    }
    KV params[64];
    int count = 0;
    parse_query_params(req, params, &count, 64);
    Object* m = kv_to_map(params, count);
    kv_free_all(params, count);
    return m;
}

static Object* req_cookie(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: cookie must be called on a request object");
    const char* name = mz_arg_string(args, 1);
    if (!name) return mz_errorf("req.cookie(name): name must be a string");
    const char* cookie_header = kv_find(req->headers, req->header_count, "Cookie");
    if (!cookie_header) return object_null_new();
    char* cookies = strdup(cookie_header);
    char* save = NULL;
    Object* out = object_null_new();
    for (char* pair = strtok_r(cookies, ";", &save); pair; pair = strtok_r(NULL, ";", &save)) {
        while (*pair == ' ') pair++;
        char* eq = strchr(pair, '=');
        if (!eq) continue;
        *eq = 0;
        if (strcmp(pair, name) == 0) {
            out = object_string_new(eq + 1);
            break;
        }
    }
    free(cookies);
    return out;
}

static Object* req_form(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: form must be called on a request object");
    const char* ctype = kv_find(req->headers, req->header_count, "Content-Type");
    if (!ctype || !strstr(ctype, "application/x-www-form-urlencoded")) {
        return mz_errorf("req.form: content type is not application/x-www-form-urlencoded");
    }
    Object* m = object_map_new();
    if (!req->body) return m;
    char* body = strdup(req->body);
    char* save = NULL;
    for (char* pair = strtok_r(body, "&", &save); pair; pair = strtok_r(NULL, "&", &save)) {
        char* eq = strchr(pair, '=');
        const char* key;
        const char* val;
        if (eq) { *eq = 0; key = pair; val = eq + 1; }
        else { key = pair; val = ""; }
        char* dk = mz_url_decode(key, 1);
        char* dv = mz_url_decode(val, 1);
        map_set(m, dk, object_string_new(dv));
        free(dk); free(dv);
    }
    free(body);
    return m;
}

static Object* req_ip(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: ip must be called on a request object");
    return object_string_new(req->client_ip);
}
static Object* req_method(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: method must be called on a request object");
    return object_string_new(req->method);
}
static Object* req_path(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: path must be called on a request object");
    return object_string_new(req->path);
}
static Object* req_query_string(Object* args) {
    HttpRequestState* req = req_self(args);
    if (!req) return mz_errorf("req: query_string must be called on a request object");
    return object_string_new(req->query_string);
}

static const NativeMethod g_req_methods[] = {
    { "json", req_json },
    { "body", req_body },
    { "header", req_header },
    { "headers", req_headers_all },
    { "param", req_param },
    { "query", req_query },
    { "cookie", req_cookie },
    { "form", req_form },
    { "ip", req_ip },
    { "method", req_method },
    { "path", req_path },
    { "query_string", req_query_string },
};

namespace { const NativeDef g_req_def = {
    "request",
    g_req_methods,
    (int)(sizeof(g_req_methods) / sizeof(g_req_methods[0])),
    NULL,
}; } // namespace

/* ---- response methods ---- */

static Object* res_status(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: status must be called on a response object");
    int err = 0;
    long long code = mz_arg_int(args, 1, &err);
    if (!err || code < 100 || code > 599) return mz_errorf("res.status(code): code must be 100..599");
    res->status = (int)code;
    return args->as.array.elements[0];   /* chainable: returns self */
}

static Object* res_set_ct(ResponseState* res, const char* ct) {
    snprintf(res->content_type, sizeof(res->content_type), "%s", ct);
    return NULL;
}

static Object* res_html(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: html must be called on a response object");
    const char* body = mz_arg_string(args, 1);
    if (!body) return mz_errorf("res.html(body): body must be a string");
    res_set_ct(res, "text/html; charset=utf-8");
    free(res->body);
    res->body = NULL;
    res->body_len = 0;
    res_append(res, body);
    return args->as.array.elements[0];
}

static Object* res_text(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: text must be called on a response object");
    const char* body = mz_arg_string(args, 1);
    if (!body) return mz_errorf("res.text(body): body must be a string");
    res_set_ct(res, "text/plain; charset=utf-8");
    free(res->body);
    res->body = NULL;
    res->body_len = 0;
    res_append(res, body);
    return args->as.array.elements[0];
}

static Object* res_json(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: json must be called on a response object");
    if (mz_argc(args) < 2) return mz_errorf("res.json(value): expected a value");
    char errbuf[256];
    char* json = mz_json_stringify(args->as.array.elements[1], errbuf, sizeof(errbuf));
    if (!json) return object_error_new(errbuf);
    res_set_ct(res, "application/json; charset=utf-8");
    free(res->body);
    res->body = NULL;
    res->body_len = 0;
    res_append(res, json);
    free(json);
    return args->as.array.elements[0];
}

static Object* res_header(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: header must be called on a response object");
    const char* k = mz_arg_string(args, 1);
    const char* v = mz_arg_string(args, 2);
    if (!k || !v) return mz_errorf("res.header(name, value): name and value must be strings");
    res_set_header(res, k, v);
    return args->as.array.elements[0];
}

static Object* res_cookie(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: cookie must be called on a response object");
    const char* name = mz_arg_string(args, 1);
    const char* value = mz_arg_string(args, 2);
    if (!name || !value) return mz_errorf("res.cookie(name, value[, opts]): name and value must be strings");
    /* Sanitize: reject CR/LF and separators in name/value (header injection) */
    for (const char* p = name; *p; p++) {
        if (*p == '\r' || *p == '\n' || *p == ';' || *p == '=') {
            return mz_errorf("res.cookie: invalid characters in cookie name");
        }
    }
    for (const char* p = value; *p; p++) {
        if (*p == '\r' || *p == '\n' || *p == ';') {
            return mz_errorf("res.cookie: invalid characters in cookie value");
        }
    }
    char cookie[1024];
    snprintf(cookie, sizeof(cookie), "%s=%s", name, value);
    if (mz_argc(args) >= 4) {
        Object* opts = mz_arg_map(args, 3);
        if (opts) {
            long long max_age = mz_map_get_int(opts, "max_age", -1);
            if (max_age >= 0) {
                char part[64];
                snprintf(part, sizeof(part), "; Max-Age=%lld", max_age);
                strncat(cookie, part, sizeof(cookie) - strlen(cookie) - 1);
            }
            char* path = mz_map_get_string(opts, "path");
            if (path) {
                char part[256];
                snprintf(part, sizeof(part), "; Path=%s", path);
                strncat(cookie, part, sizeof(cookie) - strlen(cookie) - 1);
                free(path);
            } else {
                strncat(cookie, "; Path=/", sizeof(cookie) - strlen(cookie) - 1);
            }
            char* domain = mz_map_get_string(opts, "domain");
            if (domain) {
                char part[256];
                snprintf(part, sizeof(part), "; Domain=%s", domain);
                strncat(cookie, part, sizeof(cookie) - strlen(cookie) - 1);
                free(domain);
            }
            long long httponly = mz_map_get_int(opts, "http_only", 0);
            if (httponly) strncat(cookie, "; HttpOnly", sizeof(cookie) - strlen(cookie) - 1);
            long long secure = mz_map_get_int(opts, "secure", 0);
            if (secure) strncat(cookie, "; Secure", sizeof(cookie) - strlen(cookie) - 1);
        }
    } else {
        strncat(cookie, "; Path=/", sizeof(cookie) - strlen(cookie) - 1);
    }
    res_set_header(res, "Set-Cookie", cookie);
    return args->as.array.elements[0];
}

static Object* res_render(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: render must be called on a response object");
    const char* tpl = mz_arg_string(args, 1);
    if (!tpl) return mz_errorf("res.render(template[, data]): template must be a string");
    Object* data = mz_argc(args) >= 3 ? args->as.array.elements[2] : NULL;

    /* Resolve the views root: server's configured root, MOZHI_VIEWS, or "views" */
    Object* self = args->as.array.elements[0];
    const char* views = NULL;
    /* The response payload points into a ConnCtx; the server root is passed
     * via the payload owner. We store the views root in a side table: */
    extern char* mz_http_views_root_for(ResponseState* res);
    char* root = mz_http_views_root_for(res);
    if (root) views = root;
    if (!views || !views[0]) {
        views = getenv("MOZHI_VIEWS");
        if (!views || !views[0]) views = "views";
    }
    char errbuf[1024];
    char* html = mz_template_render_file(views, tpl, data, errbuf, sizeof(errbuf));
    free(root);
    if (!html) {
        return mz_errorf("res.render: %s", errbuf);
    }
    res_set_ct(res, "text/html; charset=utf-8");
    free(res->body);
    res->body = NULL;
    res->body_len = 0;
    res_append(res, html);
    free(html);
    return self;
}

static Object* res_redirect(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: redirect must be called on a response object");
    const char* url = mz_arg_string(args, 1);
    if (!url) return mz_errorf("res.redirect(url[, status]): url must be a string");
    int code = 302;
    if (mz_argc(args) >= 3) {
        int err = 0;
        long long c = mz_arg_int(args, 2, &err);
        if (err && c >= 300 && c < 400) code = (int)c;
    }
    res->status = code;
    res_set_header(res, "Location", url);
    free(res->body);
    res->body = NULL;
    res->body_len = 0;
    return args->as.array.elements[0];
}

static Object* res_send(Object* args) {
    ResponseState* res = res_self(args);
    if (!res) return mz_errorf("res: send must be called on a response object");
    const char* body = mz_arg_string(args, 1);
    if (!body) return mz_errorf("res.send(body): body must be a string");
    if (!res->content_type[0]) res_set_ct(res, "application/octet-stream");
    free(res->body);
    res->body = NULL;
    res->body_len = 0;
    res_append(res, body);
    return args->as.array.elements[0];
}

static const NativeMethod g_res_methods[] = {
    { "status", res_status },
    { "html", res_html },
    { "text", res_text },
    { "json", res_json },
    { "header", res_header },
    { "cookie", res_cookie },
    { "render", res_render },
    { "redirect", res_redirect },
    { "send", res_send },
};

namespace { const NativeDef g_res_def = {
    "response",
    g_res_methods,
    (int)(sizeof(g_res_methods) / sizeof(g_res_methods[0])),
    NULL,
}; } // namespace

/* Views-root side table: response payload == &conn->res, and the ConnCtx
 * is registered with its server while a request is in flight. */
#define MAX_ACTIVE_CONNS 256
typedef struct { ResponseState* res; char views[PATH_MAX]; int used; } ViewsEntry;
static ViewsEntry g_views_table[MAX_ACTIVE_CONNS];
static pthread_mutex_t g_views_mutex = PTHREAD_MUTEX_INITIALIZER;

char* mz_http_views_root_for(ResponseState* res) {
    pthread_mutex_lock(&g_views_mutex);
    char* out = NULL;
    for (int i = 0; i < MAX_ACTIVE_CONNS; i++) {
        if (g_views_table[i].used && g_views_table[i].res == res) {
            out = strdup(g_views_table[i].views);
            break;
        }
    }
    pthread_mutex_unlock(&g_views_mutex);
    return out;
}

static void views_register(ResponseState* res, const char* views) {
    pthread_mutex_lock(&g_views_mutex);
    for (int i = 0; i < MAX_ACTIVE_CONNS; i++) {
        if (!g_views_table[i].used) {
            g_views_table[i].used = 1;
            g_views_table[i].res = res;
            snprintf(g_views_table[i].views, sizeof(g_views_table[i].views), "%s",
                     views && views[0] ? views : "");
            pthread_mutex_unlock(&g_views_mutex);
            return;
        }
    }
    pthread_mutex_unlock(&g_views_mutex);
}

static void views_unregister(ResponseState* res) {
    pthread_mutex_lock(&g_views_mutex);
    for (int i = 0; i < MAX_ACTIVE_CONNS; i++) {
        if (g_views_table[i].used && g_views_table[i].res == res) {
            g_views_table[i].used = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_views_mutex);
}

/* ================== middleware continuation ================== */

typedef struct {
    HttpServer* srv;
    ConnCtx* conn;
    Object* req_obj;
    Object* res_obj;
    int index;                  /* next chain position to run */
    Object* final_handler;      /* route handler at the end of the chain */
} NextState;

namespace { extern const NativeDef g_next_def; }

/* Call a handler with (req, res) and handle errors (500 path). */
static void invoke_handler(HttpServer* srv, ConnCtx* conn, Object* handler,
                           Object* req_obj, Object* res_obj) {
    Interpreter* interp = interpreter_current();
    if (!interp) return;
    Object** args = static_cast<Object**>(malloc(sizeof(Object*) * 2));
    args[0] = object_clone(req_obj);
    args[1] = object_clone(res_obj);
    Object* h = object_clone(handler);
    Object* result = interpreter_call_function(interp, h, args, 2);
    object_free(h);
    if (result && result->type == OBJ_ERROR) {
        fprintf(stderr, "mozhi-web: handler error on %s %s: %s\n",
                conn->req.method, conn->req.path,
                result->as.error.message ? result->as.error.message : "?");
        if (srv->error_handler) {
            Object** eargs = static_cast<Object**>(malloc(sizeof(Object*) * 3));
            eargs[0] = object_clone(req_obj);
            eargs[1] = object_clone(res_obj);
            eargs[2] = object_string_new(result->as.error.message);
            Object* eh = object_clone(srv->error_handler);
            Object* eres = interpreter_call_function(interp, eh, eargs, 3);
            object_free(eh);
            object_free(eres);
        } else {
            default_server_error(conn);
        }
    }
    object_free(result);
}

static Object* next_call(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("next: invalid call");
    Object* self = args->as.array.elements[0];
    if (!self || self->type != OBJ_NATIVE || self->as.native.def != &g_next_def) {
        return mz_errorf("next: invalid receiver");
    }
    NextState* st = (NextState*)self->as.native.payload;

    if (st->index < st->srv->mw_count) {
        Interpreter* interp = interpreter_current();
        if (!interp) return mz_errorf("next: no interpreter");
        Object* mw = object_clone(st->srv->middleware[st->index]);
        Object** call_args = static_cast<Object**>(malloc(sizeof(Object*) * 3));
        call_args[0] = object_clone(st->req_obj);
        call_args[1] = object_clone(st->res_obj);
        NextState* nst = static_cast<NextState*>(calloc(1, sizeof(NextState)));
        nst->srv = st->srv;
        nst->conn = st->conn;
        nst->req_obj = st->req_obj;
        nst->res_obj = st->res_obj;
        nst->index = st->index + 1;
        nst->final_handler = st->final_handler;
        call_args[2] = object_native_new(&g_next_def, nst);
        Object* result = interpreter_call_function(interp, mw, call_args, 3);
        object_free(mw);
        object_free(result);
        return object_null_new();
    }

    /* end of middleware chain: run the final route handler */
    if (st->final_handler) {
        invoke_handler(st->srv, st->conn, st->final_handler, st->req_obj, st->res_obj);
    }
    return object_null_new();
}

static const NativeMethod g_next_methods[] = {
    { "call", next_call },
};

namespace { const NativeDef g_next_def = {
    "next",
    g_next_methods,
    1,
    NULL,
}; } // namespace

/* ================== server methods ================== */

namespace { extern const NativeDef g_server_def; }

static HttpServer* srv_self(Object* args) {
    if (mz_argc(args) < 1) return NULL;
    Object* self = args->as.array.elements[0];
    if (!self || self->type != OBJ_NATIVE || self->as.native.def != &g_server_def) return NULL;
    return (HttpServer*)self->as.native.payload;
}

static void srv_add_route(HttpServer* srv, const char* method, const char* pattern, Object* handler) {
    if (srv->route_count >= srv->route_cap) {
        srv->route_cap = srv->route_cap < 8 ? 8 : srv->route_cap * 2;
        srv->routes = static_cast<Route*>(realloc(srv->routes, sizeof(Route) * (size_t)srv->route_cap));
    }
    Route* r = &srv->routes[srv->route_count++];
    snprintf(r->method, sizeof(r->method), "%s", method);
    for (char* p = r->method; *p; p++) *p = (char)toupper((unsigned char)*p);
    snprintf(r->pattern, sizeof(r->pattern), "%s", pattern);
    r->handler = object_clone(handler);
}

#define DEFINE_ROUTE_SETTER(METHOD) \
static Object* srv_add_##METHOD(Object* args) { \
    HttpServer* srv = srv_self(args); \
    if (!srv) return mz_errorf("app: route methods must be called on a server object"); \
    const char* pattern = mz_arg_string(args, 1); \
    if (!pattern || pattern[0] != '/') return mz_errorf("app." #METHOD "(path, handler): path must start with '/'"); \
    if (mz_argc(args) < 2) return mz_errorf("app." #METHOD "(path, handler): handler must be a function"); \
    Object* handler = args->as.array.elements[2]; \
    if (!handler || handler->type != OBJ_FUNCTION) return mz_errorf("app." #METHOD "(path, handler): handler must be a function"); \
    srv_add_route(srv, #METHOD, pattern, handler); \
    return args->as.array.elements[0]; \
}

DEFINE_ROUTE_SETTER(get)
DEFINE_ROUTE_SETTER(post)
DEFINE_ROUTE_SETTER(put)
DEFINE_ROUTE_SETTER(patch)
DEFINE_ROUTE_SETTER(delete)
DEFINE_ROUTE_SETTER(options)
DEFINE_ROUTE_SETTER(head)

static Object* srv_use(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: use must be called on a server object");
    if (mz_argc(args) < 1) return mz_errorf("app.use(handler): handler must be a function");
    Object* handler = args->as.array.elements[1];
    if (!handler || handler->type != OBJ_FUNCTION) {
        return mz_errorf("app.use(handler): handler must be a function");
    }
    if (srv->mw_count >= srv->mw_cap) {
        srv->mw_cap = srv->mw_cap < 4 ? 4 : srv->mw_cap * 2;
        srv->middleware = static_cast<Object**>(realloc(srv->middleware, sizeof(Object*) * (size_t)srv->mw_cap));
    }
    srv->middleware[srv->mw_count++] = object_clone(handler);
    return args->as.array.elements[0];
}

static Object* srv_static(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: static must be called on a server object");
    const char* root = mz_arg_string(args, 1);
    if (!root) return mz_errorf("app.static(root): root must be a string");
    char errbuf[512];
    extern char* mz_fs_resolve_for(const char* root, const char* rel, char* errbuf, size_t errlen);
    char* resolved = mz_fs_resolve_for(".", root, errbuf, sizeof(errbuf));
    if (!resolved) return object_error_new(errbuf);
    snprintf(srv->public_root, sizeof(srv->public_root), "%s", resolved);
    srv->has_public = 1;
    free(resolved);
    return args->as.array.elements[0];
}

static Object* srv_views(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: views must be called on a server object");
    const char* root = mz_arg_string(args, 1);
    if (!root) return mz_errorf("app.views(root): root must be a string");
    char resolved[PATH_MAX];
    if (root[0] == '/') {
        snprintf(resolved, sizeof(resolved), "%s", root);
    } else {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, ".");
        snprintf(resolved, sizeof(resolved), "%s/%s", cwd, root);
    }
    snprintf(srv->views_root, sizeof(srv->views_root), "%s", resolved);
    srv->has_views = 1;
    return args->as.array.elements[0];
}

static Object* srv_config(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: config must be called on a server object");
    Object* config = mz_arg_map(args, 1);
    if (!config) return mz_errorf("app.config({read_timeout, body_limit, log}): expected a config map");
    long long rt = mz_map_get_int(config, "read_timeout", -1);
    if (rt > 0 && rt <= 3600) srv->read_timeout = (int)rt;
    long long bl = mz_map_get_int(config, "body_limit", -1);
    if (bl > 0 && bl <= 512LL * 1024 * 1024) srv->body_limit = (long)bl;
    Object* logv = map_get(config, "log");
    if (logv && logv->type == OBJ_BOOLEAN) srv->log_requests = logv->as.bool_val;
    Object* hostv = map_get(config, "host");
    if (hostv && hostv->type == OBJ_STRING) {
        snprintf(srv->host, sizeof(srv->host), "%s", hostv->as.string_val);
    }
    Object* portv = map_get(config, "port");
    if (portv && portv->type == OBJ_INT && portv->as.int_val > 0 && portv->as.int_val < 65536) {
        srv->port = (int)portv->as.int_val;
    }
    return args->as.array.elements[0];
}

static Object* srv_not_found(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: not_found must be called on a server object");
    if (mz_argc(args) < 1) return mz_errorf("app.not_found(handler): handler must be a function");
    Object* handler = args->as.array.elements[1];
    if (!handler || handler->type != OBJ_FUNCTION) {
        return mz_errorf("app.not_found(handler): handler must be a function");
    }
    srv->not_found_handler = object_clone(handler);
    return args->as.array.elements[0];
}

static Object* srv_error(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: error must be called on a server object");
    if (mz_argc(args) < 1) return mz_errorf("app.error(handler): handler must be a function");
    Object* handler = args->as.array.elements[1];
    if (!handler || handler->type != OBJ_FUNCTION) {
        return mz_errorf("app.error(handler): handler must be a function");
    }
    srv->error_handler = object_clone(handler);
    return args->as.array.elements[0];
}

static Object* srv_shutdown(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: shutdown must be called on a server object");
    srv->want_shutdown = 1;
    return object_null_new();
}

/* serialize the response into a malloc'd buffer */
static char* build_response(ConnCtx* conn, int omit_body, size_t* out_len) {
    ResponseState* res = &conn->res;
    char head[4096];
    size_t body_len = res->body_len;
    int status = res->status > 0 ? res->status : 200;
    const char* ctype = res->content_type[0] ? res->content_type : "text/html; charset=utf-8";

    size_t n = (size_t)snprintf(head, sizeof(head),
        "HTTP/1.1 %d %s\r\n"
        "Server: Mozhi/3.0\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n",
        status, status_text(status), ctype, omit_body ? 0 : body_len);
    for (int i = 0; i < res->header_count; i++) {
        n += (size_t)snprintf(head + n, sizeof(head) - n, "%s: %s\r\n", res->headers[i].k, res->headers[i].v);
    }
    snprintf(head + n, sizeof(head) - n, "\r\n");

    size_t head_len = strlen(head);
    size_t total = head_len + (omit_body ? 0 : body_len);
    char* buf = static_cast<char*>(malloc(total + 1));
    memcpy(buf, head, head_len);
    if (!omit_body && body_len > 0) memcpy(buf + head_len, res->body, body_len);
    buf[total] = 0;
    *out_len = total;
    return buf;
}

static int send_all(int fd, const char* buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n <= 0) return 0;
        sent += (size_t)n;
    }
    return 1;
}

/* serve a static file if one matches; returns 1 if handled */
static int try_static_file(HttpServer* srv, ConnCtx* conn) {
    if (!srv->has_public) return 0;
    const char* method = conn->req.method;
    int is_get = strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0;
    if (!is_get) return 0;

    const char* url_path = conn->req.path;
    if (strstr(url_path, "..")) return 0;

    char fullpath[PATH_MAX];
    if (strcmp(url_path, "/") == 0) {
        snprintf(fullpath, sizeof(fullpath), "%s/index.html", srv->public_root);
    } else {
        /* strip leading '/' */
        while (*url_path == '/') url_path++;
        snprintf(fullpath, sizeof(fullpath), "%s/%s", srv->public_root, url_path);
    }

    /* resolve symlinks and verify containment */
    char resolved[PATH_MAX];
    if (!realpath(fullpath, resolved)) return 0;
    size_t pl = strlen(srv->public_root);
    if (strncmp(resolved, srv->public_root, pl) != 0 ||
        (resolved[pl] != '/' && resolved[pl] != 0)) {
        return 0;
    }

    struct stat st;
    if (stat(resolved, &st) != 0) return 0;
    if (S_ISDIR(st.st_mode)) {
        char with_index[PATH_MAX];
        snprintf(with_index, sizeof(with_index), "%s/index.html", resolved);
        if (stat(with_index, &st) != 0) return 0;
        snprintf(resolved, sizeof(resolved), "%s", with_index);
    }
    if (st.st_size > 64LL * 1024 * 1024) return 0;   /* 64MB cap */

    FILE* f = fopen(resolved, "rb");
    if (!f) return 0;
    char* buf = static_cast<char*>(malloc((size_t)st.st_size + 1));
    size_t rd = fread(buf, 1, (size_t)st.st_size, f);
    fclose(f);

    conn->res.status = 200;
    snprintf(conn->res.content_type, sizeof(conn->res.content_type), "%s", mime_type(resolved));
    free(conn->res.body);
    conn->res.body = buf;
    conn->res.body_len = rd;
    conn->res.has_body = 1;
    return 1;
}

/* default 404 body (production-safe: no internals) */
static void default_not_found(ConnCtx* conn) {
    conn->res.status = 404;
    snprintf(conn->res.content_type, sizeof(conn->res.content_type), "text/html; charset=utf-8");
    free(conn->res.body);
    conn->res.body = NULL;
    conn->res.body_len = 0;
    res_append(&conn->res, "<!DOCTYPE html><html><head><title>404 Not Found</title></head>"
                           "<body><h1>404 Not Found</h1><p>The requested resource was not found.</p>"
                           "<hr><small>Mozhi</small></body></html>");
}

static void default_server_error(ConnCtx* conn) {
    conn->res.status = 500;
    snprintf(conn->res.content_type, sizeof(conn->res.content_type), "text/html; charset=utf-8");
    free(conn->res.body);
    conn->res.body = NULL;
    conn->res.body_len = 0;
    res_append(&conn->res, "<!DOCTYPE html><html><head><title>500 Internal Server Error</title></head>"
                           "<body><h1>500 Internal Server Error</h1>"
                           "<p>The server encountered an error processing this request.</p>"
                           "<hr><small>Mozhi</small></body></html>");
}

/* run the middleware chain + final handler; needs runtime lock held */
static void dispatch_request(HttpServer* srv, ConnCtx* conn, Object* req_obj, Object* res_obj) {
    int chain_len = srv->mw_count;
    Object* handler = NULL;

    Route* route = find_route(srv, conn->req.method, conn->req.path,
                              conn->req.params, &conn->req.param_count);
    if (route) {
        handler = route->handler;
    } else if (strcmp(conn->req.method, "OPTIONS") == 0) {
        /* auto-OPTIONS: advertise allowed methods */
        char allow[128] = "OPTIONS";
        for (int i = 0; i < srv->route_count; i++) {
            KV tmp[32];
            int tc = 0;
            if (route_match(srv->routes[i].pattern, conn->req.path, tmp, &tc) >= 0) {
                if (strlen(allow) + 8 < sizeof(allow) &&
                    !strstr(allow, srv->routes[i].method)) {
                    strcat(allow, ", ");
                    strcat(allow, srv->routes[i].method);
                }
                kv_free_all(tmp, tc);
            }
        }
        conn->res.status = 204;
        res_set_header(&conn->res, "Allow", allow);
        return;
    } else if (try_static_file(srv, conn)) {
        return;
    } else if (srv->not_found_handler) {
        handler = srv->not_found_handler;
    } else {
        default_not_found(conn);
        return;
    }

    /* Build the middleware chain call (final link = route handler) */
    if (chain_len > 0) {
        Interpreter* interp = interpreter_current();
        if (!interp) return;
        Object** args = static_cast<Object**>(malloc(sizeof(Object*) * 3));
        args[0] = object_clone(req_obj);
        args[1] = object_clone(res_obj);
        NextState* nst = static_cast<NextState*>(calloc(1, sizeof(NextState)));
        nst->srv = srv;
        nst->conn = conn;
        nst->req_obj = req_obj;
        nst->res_obj = res_obj;
        nst->index = 1;
        nst->final_handler = handler;
        args[2] = object_native_new(&g_next_def, nst);
        Object* mw = object_clone(srv->middleware[0]);
        Object* result = interpreter_call_function(interp, mw, args, 3);
        object_free(mw);
        if (result && result->type == OBJ_ERROR) {
            fprintf(stderr, "mozhi-web: middleware error on %s %s: %s\n",
                    conn->req.method, conn->req.path,
                    result->as.error.message ? result->as.error.message : "?");
            if (srv->error_handler) {
                Object** eargs = static_cast<Object**>(malloc(sizeof(Object*) * 3));
                eargs[0] = object_clone(req_obj);
                eargs[1] = object_clone(res_obj);
                eargs[2] = object_string_new(result->as.error.message);
                Object* eh = object_clone(srv->error_handler);
                Object* eres = interpreter_call_function(interp, eh, eargs, 3);
                object_free(eh);
                object_free(eres);
            } else {
                default_server_error(conn);
            }
        }
        object_free(result);
    } else {
        invoke_handler(srv, conn, handler, req_obj, res_obj);
    }
}

/* worker thread: read -> dispatch -> respond */
typedef struct {
    HttpServer* srv;
    int fd;
    char client_ip[64];
} WorkerArg;

static void* worker_main(void* raw) {
    WorkerArg* warg = (WorkerArg*)raw;
    HttpServer* srv = warg->srv;
    int fd = warg->fd;

    struct timeval tv;
    tv.tv_sec = srv->read_timeout;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    ConnCtx conn;
    conn_reset(&conn);
    conn.req.client_ip[0] = 0;
    snprintf(conn.req.client_ip, sizeof(conn.req.client_ip), "%s", warg->client_ip);

    int parse_ok = parse_request_head(fd, &conn.req, srv->read_timeout);
    size_t status_code = 0;

    if (!parse_ok) {
        conn.res.status = 400;
        snprintf(conn.res.content_type, sizeof(conn.res.content_type), "text/html; charset=utf-8");
        res_append(&conn.res, "<h1>400 Bad Request</h1>");
        size_t rlen;
        char* resp = build_response(&conn, 0, &rlen);
        send_all(fd, resp, rlen);
        free(resp);
        conn_free(&conn);
        free(warg);
        srv->active_conns--;
        close(fd);
        return NULL;
    }

    /* body */
    const char* clen_str = kv_find(conn.req.headers, conn.req.header_count, "Content-Length");
    const char* te = kv_find(conn.req.headers, conn.req.header_count, "Transfer-Encoding");
    long content_length = 0;
    if (te && strstr(te, "chunked")) {
        conn.res.status = 501;
        snprintf(conn.res.content_type, sizeof(conn.res.content_type), "text/html; charset=utf-8");
        res_append(&conn.res, "<h1>501 Not Implemented</h1><p>Chunked request bodies are not supported.</p>");
        size_t rlen;
        char* resp = build_response(&conn, 0, &rlen);
        send_all(fd, resp, rlen);
        free(resp);
        conn_free(&conn);
        free(warg);
        srv->active_conns--;
        close(fd);
        return NULL;
    }
    if (clen_str) content_length = strtol(clen_str, NULL, 10);
    if (content_length < 0) content_length = 0;
    if (content_length > srv->body_limit) {
        conn.res.status = 413;
        snprintf(conn.res.content_type, sizeof(conn.res.content_type), "text/html; charset=utf-8");
        res_append(&conn.res, "<h1>413 Payload Too Large</h1>");
        size_t rlen;
        char* resp = build_response(&conn, 0, &rlen);
        send_all(fd, resp, rlen);
        free(resp);
        conn_free(&conn);
        free(warg);
        srv->active_conns--;
        close(fd);
        return NULL;
    }
    if (content_length > 0) {
        conn.req.body = static_cast<char*>(malloc((size_t)content_length + 1));
        size_t got = 0;
        while (got < (size_t)content_length) {
            ssize_t n = recv(fd, conn.req.body + got, (size_t)content_length - got, 0);
            if (n <= 0) break;
            got += (size_t)n;
        }
        conn.req.body[got] = 0;
        conn.req.body_len = got;
    }

    /* dispatch under the runtime lock */
    mz_runtime_lock();
    {
        /* Register views root for res.render */
        views_register(&conn.res, srv->has_views ? srv->views_root : "");

        Object* req_obj = object_native_new(&g_req_def, &conn.req);
        Object* res_obj = object_native_new(&g_res_def, &conn.res);
        conn.res.status = 200;

        dispatch_request(srv, &conn, req_obj, res_obj);

        /* log */
        if (srv->log_requests) {
            printf("%s - \"%s %s\" %d %zu\n",
                   conn.req.client_ip, conn.req.method, conn.req.path,
                   conn.res.status > 0 ? conn.res.status : 200, conn.res.body_len);
            fflush(stdout);
        }

        views_unregister(&conn.res);
        object_free(req_obj);
        object_free(res_obj);
    }
    mz_runtime_unlock();

    int omit_body = strcmp(conn.req.method, "HEAD") == 0;
    size_t rlen;
    char* resp = build_response(&conn, omit_body, &rlen);
    status_code = rlen;
    (void)status_code;
    send_all(fd, resp, rlen);
    free(resp);
    conn_free(&conn);
    free(warg);
    srv->active_conns--;
    close(fd);
    return NULL;
}

/* accept loop; runs until shutdown; returns 0 normally */
static int server_serve(HttpServer* srv) {
    srv->running = 1;
    srv->want_shutdown = 0;
    while (srv->running && !srv->want_shutdown && !g_sig_shutdown && !mz_http_reload_requested()) {
        struct pollfd pfd = { srv->listen_fd, POLLIN, 0 };
        int rc = poll(&pfd, 1, 200);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (rc == 0) continue;
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int client = accept(srv->listen_fd, (struct sockaddr*)&peer, &peer_len);
        if (client < 0) continue;

        WorkerArg* warg = static_cast<WorkerArg*>(malloc(sizeof(WorkerArg)));
        warg->srv = srv;
        warg->fd = client;
        snprintf(warg->client_ip, sizeof(warg->client_ip), "%s", inet_ntoa(peer.sin_addr));
        srv->active_conns++;

        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&tid, &attr, worker_main, warg) != 0) {
            close(client);
            free(warg);
            srv->active_conns--;
            continue;
        }
        pthread_attr_destroy(&attr);
    }
    /* graceful drain: wait for in-flight requests (max 10s) */
    int waited = 0;
    while (srv->active_conns > 0 && waited < 10000) {
        struct timespec ts = { 0, 50 * 1000 * 1000 };
        nanosleep(&ts, NULL);
        waited += 50;
    }
    srv->running = 0;
    return 0;
}

static int resolve_host(const char* host, struct in_addr* out) {
    if (strcmp(host, "localhost") == 0) {
        inet_pton(AF_INET, "127.0.0.1", out);
        return 1;
    }
    if (inet_pton(AF_INET, host, out) == 1) return 1;
    struct hostent* he = gethostbyname(host);
    if (!he || !he->h_addr_list[0]) return 0;
    memcpy(out, he->h_addr_list[0], sizeof(struct in_addr));
    return 1;
}

static Object* srv_listen(Object* args) {
    HttpServer* srv = srv_self(args);
    if (!srv) return mz_errorf("app: listen must be called on a server object");
    const char* host = mz_arg_string(args, 1);
    int err = 0;
    long long port = mz_arg_int(args, 2, &err);
    if (host) snprintf(srv->host, sizeof(srv->host), "%s", host);
    if (err && port > 0) srv->port = (int)port;
    if (mz_argc(args) >= 4) {
        Object* opts = mz_arg_map(args, 3);
        if (opts) srv_config(args);
    }
    if (srv->port <= 0 || srv->port > 65535) return mz_errorf("app.listen: invalid port %d", srv->port);

    http_install_signals();

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return mz_errorf("app.listen: socket failed: %s", strerror(errno));
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)srv->port);
    if (!resolve_host(srv->host, &addr.sin_addr)) {
        close(sock);
        return mz_errorf("app.listen: cannot resolve host '%s'", srv->host);
    }
    if (bind(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        Object* e = mz_errorf("app.listen: cannot bind %s:%d (%s)", srv->host, srv->port, strerror(errno));
        close(sock);
        return e;
    }
    if (listen(sock, 128) < 0) {
        Object* e = mz_errorf("app.listen: listen failed: %s", strerror(errno));
        close(sock);
        return e;
    }
    srv->listen_fd = sock;
    printf("Mozhi server listening on http://%s:%d\n", srv->host, srv->port);
    fflush(stdout);

    server_serve(srv);
    close(sock);
    srv->listen_fd = -1;
    printf("Mozhi server stopped\n");
    return object_null_new();
}

static const NativeMethod g_server_methods[] = {
    { "get", srv_add_get },
    { "post", srv_add_post },
    { "put", srv_add_put },
    { "patch", srv_add_patch },
    { "delete", srv_add_delete },
    { "options", srv_add_options },
    { "head", srv_add_head },
    { "use", srv_use },
    { "static", srv_static },
    { "views", srv_views },
    { "config", srv_config },
    { "listen", srv_listen },
    { "shutdown", srv_shutdown },
    { "not_found", srv_not_found },
    { "error", srv_error },
};

namespace { const NativeDef g_server_def = {
    "server",
    g_server_methods,
    (int)(sizeof(g_server_methods) / sizeof(g_server_methods[0])),
    NULL,
}; } // namespace

/* ================== web module ================== */

static Object* web_create(Object* args) {
    HttpServer* srv = static_cast<HttpServer*>(calloc(1, sizeof(HttpServer)));
    srv->listen_fd = -1;
    snprintf(srv->host, sizeof(srv->host), "127.0.0.1");
    srv->port = 8080;
    srv->read_timeout = DEFAULT_READ_TIMEOUT;
    srv->body_limit = DEFAULT_BODY_LIMIT;
    srv->log_requests = 1;
    Object* self = object_native_new(&g_server_def, srv);
    if (mz_argc(args) >= 1) {
        /* web.create([config]) — config map optional */
        Object* config = mz_arg_map(args, 0);
        if (config) {
            /* reuse srv_config by building args [self, config] */
            Object* sargs = object_array_new(2);
            sargs->as.array.elements[0] = self;
            sargs->as.array.elements[1] = object_clone(config);
            srv_config(sargs);
            object_free(sargs->as.array.elements[1]);
            free(sargs->as.array.elements);
            free(sargs);
        }
    }
    return self;
}

static Object* web_version_fn(Object* args) {
    (void)args;
    return object_string_new("3.1.1");
}

Object* mz_web_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "create", object_builtin_new_fn("create", web_create));
    env_set(menv, "version", object_builtin_new_fn("version", web_version_fn));
    return object_module_new("web", menv);
}

/* ================== http client ================== */

/* Recoverable result schema (documented on the docs site):
 *
 *   { ok: bool, status: int, error: string, body: string, headers: map }
 *
 * Transport failures — DNS failure, refused connection, timeout, TLS
 * handshake/certificate failure, unreachable host — return
 *
 *   { ok: false, status: 0, error: "<reason>", body: "", headers: {} }
 *
 * so a failed request never aborts the program and subsequent independent
 * requests still run. Valid HTTP error statuses (404, 500, ...) are
 * responses, not transport failures: status/body/headers are filled and
 * `ok` is (200 <= status < 300). Programming errors (malformed spec, wrong
 * argument types) still raise ordinary language errors.
 *
 * HTTPS is native TLS via OpenSSL when built with MZ_HAVE_OPENSSL
 * (certificate chain + hostname verification ON, OS trusted store, SNI).
 * Without a TLS-enabled build, https:// URLs return a recoverable error.
 * Timeouts: connect_timeout (default 10s) for TCP connect, timeout
 * (default 15s) for the total request, both configurable per call. */

#ifdef MZ_HAVE_OPENSSL
#include "mz_tls.h"  /* lazy TLS loader: libssl/libcrypto dlopen'd on first use */
#endif
#include <fcntl.h>

#define DEFAULT_CONNECT_TIMEOUT 10  /* seconds */
#define CLIENT_MAX_RESPONSE (64 * 1024 * 1024)  /* 64 MB response cap */

typedef struct {
    int status;
    char* body;
    size_t body_len;
    Object* headers;   /* map or NULL */
} ClientResponse;

static void client_response_free(ClientResponse* r) {
    free(r->body);
    if (r->headers) object_free(r->headers);
}

/* Friendly transport-error text (errno -> message). */
static const char* client_errno_message(int e) {
    switch (e) {
        case ECONNREFUSED: return "Connection refused";
        case EHOSTUNREACH: return "No route to host";
        case ENETUNREACH:  return "Network unreachable";
        case ETIMEDOUT:    return "Connection timed out";
        case ECONNRESET:   return "Connection reset by peer";
        case EPIPE:        return "Broken pipe";
        case EACCES: case EPERM: return "Permission denied";
        default: return strerror(e);
    }
}

/* DNS lookup failure (gethostbyname h_errno) -> message. */
static void client_dns_error(const char* host, int he, char* errbuf, size_t errlen) {
    switch (he) {
        case HOST_NOT_FOUND:
        case NO_DATA:
            snprintf(errbuf, errlen, "DNS resolution failed for '%s'", host);
            break;
        case TRY_AGAIN:
            snprintf(errbuf, errlen, "temporary DNS failure for '%s'", host);
            break;
        default:
            snprintf(errbuf, errlen, "DNS resolution failed for '%s'", host);
            break;
    }
}

/* The recoverable failure result: { ok:false, status:0, error, body:"", headers:{} } */
static Object* client_error_map(const char* err) {
    Object* result = object_map_new();
    map_set(result, "ok", object_boolean_new(0));
    map_set(result, "status", object_int_new(0));
    map_set(result, "error", object_string_new(err && err[0] ? err : "unknown transport error"));
    map_set(result, "body", object_string_new(""));
    map_set(result, "headers", object_map_new());
    return result;
}

/* Non-blocking TCP connect with a timeout. Returns 1 on success, 0 with a
 * message in errbuf on failure (the fd is NOT closed here). */
static int client_connect_with_timeout(int fd, struct sockaddr_in* addr,
                                       int timeout_sec, char* errbuf, size_t errlen) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int rc = connect(fd, (struct sockaddr*)addr, sizeof(*addr));
    if (rc < 0 && errno != EINPROGRESS) {
        snprintf(errbuf, errlen, "%s", client_errno_message(errno));
        return 0;
    }
    if (rc != 0) {
        struct pollfd pfd = { fd, POLLOUT, 0 };
        int to_ms = timeout_sec > 0 ? timeout_sec * 1000 : DEFAULT_CONNECT_TIMEOUT * 1000;
        int pret = poll(&pfd, 1, to_ms);
        if (pret == 0) {
            snprintf(errbuf, errlen, "connection timed out after %d seconds",
                     timeout_sec > 0 ? timeout_sec : DEFAULT_CONNECT_TIMEOUT);
            return 0;
        }
        if (pret < 0) {
            snprintf(errbuf, errlen, "%s", client_errno_message(errno));
            return 0;
        }
        int soerr = 0;
        socklen_t slen = sizeof(soerr);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen);
        if (soerr != 0) {
            snprintf(errbuf, errlen, "%s", client_errno_message(soerr));
            return 0;
        }
    }
    if (flags >= 0) fcntl(fd, F_SETFL, flags); /* back to blocking I/O */
    return 1;
}

#ifdef MZ_HAVE_OPENSSL
/* TLS handshake over an established TCP socket. Certificate chain and
 * hostname verification are always ON (MZ_TLS_VERIFY_PEER + SSL_set1_host);
 * trusted roots come from the OS store. Returns the SSL handle (which owns
 * a reference to its CTX) or NULL with a message in errbuf.
 *
 * v3.20.0: libssl/libcrypto are dlopen'd lazily here (mz_tls.h) — when the
 * shared libraries are absent at runtime this returns NULL with a clear
 * message, exactly like a TLS handshake failure. */
static SSL* client_tls_connect(int fd, const char* host, char* errbuf, size_t errlen) {
    if (mz_tls_init() != 0) {
        snprintf(errbuf, errlen, "https:// requires TLS libraries (libssl/libcrypto), "
                                 "which are not available on this system; use http://");
        return NULL;
    }
    SSL_CTX* ctx = mz_tls_CTX_new(mz_tls_client_method());
    if (!ctx) {
        snprintf(errbuf, errlen, "TLS context allocation failed");
        return NULL;
    }
    mz_tls_CTX_set_verify(ctx, MZ_TLS_VERIFY_PEER, NULL);
    mz_tls_CTX_set_default_verify_paths(ctx);
    SSL* ssl = mz_tls_new(ctx);
    if (!ssl || mz_tls_set_fd(ssl, fd) != 1 ||
        mz_tls_set_tlsext_host_name(ssl, host) != 1 ||
        mz_tls_set1_host(ssl, host) != 1 || mz_tls_connect(ssl) != 1) {
        unsigned long e = mz_tls_ERR_get_error();
        char buf[256] = {0};
        mz_tls_ERR_error_string_n(e, buf, sizeof(buf));
        snprintf(errbuf, errlen, "TLS handshake failed: %s",
                 buf[0] ? buf : "certificate or protocol error");
        if (ssl) mz_tls_free(ssl);
        mz_tls_CTX_free(ctx);
        return NULL;
    }
    return ssl;  /* CTX is reference-counted by mz_tls_new; released with mz_tls_free */
}

static void client_tls_free(SSL* ssl) {
    if (ssl) mz_tls_free(ssl);  /* also releases the referenced CTX */
}
#endif

/* Read the whole response with a total deadline and a hard size cap.
 * `tls` is NULL for plain TCP. Returns 1 and fills out/out_len on success
 * (at least one byte received), 0 with errbuf filled on failure/timeout. */
static int client_read_all(int fd, void* tls, int timeout_sec,
                           char** out, size_t* out_len, char* errbuf, size_t errlen) {
    size_t cap = 65536;
    size_t len = 0;
    char* buf = static_cast<char*>(malloc(cap));
    time_t deadline = time(NULL) + (timeout_sec > 0 ? timeout_sec : DEFAULT_READ_TIMEOUT);
    while (1) {
        long remaining = (long)(deadline - time(NULL));
        if (remaining <= 0) {
            free(buf);
            snprintf(errbuf, errlen, "request timed out after %d seconds",
                     timeout_sec > 0 ? timeout_sec : DEFAULT_READ_TIMEOUT);
            return 0;
        }
        struct timeval tv = { remaining, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ssize_t n;
#ifdef MZ_HAVE_OPENSSL
        if (tls) {
            SSL* ssl = (SSL*)tls;
            n = mz_tls_read(ssl, buf + len, (int)(cap - len - 1));
            if (n < 0) {
                int se = mz_tls_get_error(ssl, (int)n);
                if (se == MZ_TLS_ERR_WANT_READ || se == MZ_TLS_ERR_WANT_WRITE) continue;
                free(buf);
                unsigned long e = mz_tls_ERR_get_error();
                char msg[192] = {0};
                mz_tls_ERR_error_string_n(e, msg, sizeof(msg));
                snprintf(errbuf, errlen, "error while reading response: %s",
                         msg[0] ? msg : "TLS read failed");
                return 0;
            }
        } else
#endif
        {
            n = recv(fd, buf + len, cap - len - 1, 0);
            if (n < 0) {
                int e = errno;
                free(buf);
                if (e == EAGAIN || e == EWOULDBLOCK) {
                    snprintf(errbuf, errlen, "request timed out after %d seconds",
                             timeout_sec > 0 ? timeout_sec : DEFAULT_READ_TIMEOUT);
                } else {
                    snprintf(errbuf, errlen, "error while reading response: %s",
                             client_errno_message(e));
                }
                return 0;
            }
        }
        if (n == 0) break;
        len += (size_t)n;
        if (len + REQ_BUF_CHUNK > cap) {
            if (cap >= CLIENT_MAX_RESPONSE) {
                free(buf);
                snprintf(errbuf, errlen, "response exceeded the %d MB response limit",
                         (int)(CLIENT_MAX_RESPONSE / (1024 * 1024)));
                return 0;
            }
            cap = cap * 2;
            buf = static_cast<char*>(realloc(buf, cap));
        }
    }
    buf[len] = 0;
    *out = buf;
    *out_len = len;
    if (len == 0) {
        free(buf);
        snprintf(errbuf, errlen, "no response from server");
        return 0;
    }
    return 1;
}

/* De-chunk an HTTP body (in place within provided buffer). Returns malloc'd. */
static char* dechunk(const char* body, size_t* out_len) {
    size_t cap = strlen(body) + 1;
    char* out = static_cast<char*>(malloc(cap));
    size_t o = 0;
    const char* p = body;
    while (*p) {
        char* end = NULL;
        long chunk_len = strtol(p, &end, 16);
        if (end == p || chunk_len < 0) break;
        p = end;
        while (*p == '\r' || *p == '\n') p++;
        if (chunk_len == 0) break;
        if (o + (size_t)chunk_len + 1 > cap) {
            cap = (o + (size_t)chunk_len + 1) * 2;
            out = static_cast<char*>(realloc(out, cap));
        }
        memcpy(out + o, p, (size_t)chunk_len);
        o += (size_t)chunk_len;
        p += (size_t)chunk_len;
        while (*p == '\r' || *p == '\n') p++;
    }
    out[o] = 0;
    *out_len = o;
    return out;
}

/* Perform one HTTP(S) request. ALWAYS returns the recoverable result map —
 * transport failures are values, never aborting errors. */
static Object* client_do_ex(const char* method, const char* url, const char* body,
                            Object* headers_map, const char* content_type,
                            int connect_timeout, int total_timeout) {
    char errbuf[512] = {0};
    char host[256] = {0};
    char path[1024] = {0};
    int port = 80;
    int is_tls = 0;
    const char* u = url;
    if (strncmp(u, "http://", 7) == 0) u += 7;
    else if (strncmp(u, "https://", 8) == 0) {
        u += 8;
        port = 443;
        is_tls = 1;
#ifndef MZ_HAVE_OPENSSL
        return client_error_map(
            "https:// requires a TLS-enabled build (rebuild the interpreter "
            "with OpenSSL available); use http:// or install a TLS build");
#endif
    }
    const char* slash = strchr(u, '/');
    if (slash) {
        size_t hlen = (size_t)(slash - u);
        if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
        memcpy(host, u, hlen);
        snprintf(path, sizeof(path), "%s", slash);
    } else {
        snprintf(host, sizeof(host), "%s", u);
        strcpy(path, "/");
    }
    char* colon = strchr(host, ':');
    if (colon) { *colon = 0; port = atoi(colon + 1); }
    if (!host[0]) return client_error_map("invalid URL (no host)");

    /* DNS (blocking; the resolver library offers no portable timeout) */
    struct hostent* he = gethostbyname(host);
    if (!he) {
        client_dns_error(host, h_errno, errbuf, sizeof(errbuf));
        return client_error_map(errbuf);
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        snprintf(errbuf, sizeof(errbuf), "socket failed: %s", client_errno_message(errno));
        return client_error_map(errbuf);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    memcpy(&addr.sin_addr, he->h_addr_list[0], (size_t)he->h_length);

    if (!client_connect_with_timeout(fd, &addr, connect_timeout, errbuf, sizeof(errbuf))) {
        close(fd);
        char withhost[600];
        snprintf(withhost, sizeof(withhost), "%s (connecting to %s:%d)", errbuf, host, port);
        return client_error_map(withhost);
    }

#ifdef MZ_HAVE_OPENSSL
    SSL* ssl = NULL;
    if (is_tls) {
        ssl = client_tls_connect(fd, host, errbuf, sizeof(errbuf));
        if (!ssl) {
            close(fd);
            return client_error_map(errbuf);
        }
    }
#endif

    /* build request */
    size_t cap = 2048 + (body ? strlen(body) : 0);
    char* req = static_cast<char*>(malloc(cap));
    size_t n = 0;
    n += (size_t)snprintf(req + n, cap - n, "%s %s HTTP/1.1\r\n", method, path);
    n += (size_t)snprintf(req + n, cap - n, "Host: %s\r\n", host);
    n += (size_t)snprintf(req + n, cap - n, "User-Agent: Mozhi/" MOZHI_VERSION "\r\n");
    n += (size_t)snprintf(req + n, cap - n, "Connection: close\r\n");
    n += (size_t)snprintf(req + n, cap - n, "Content-Length: %zu\r\n", body ? strlen(body) : 0);
    if (content_type) {
        n += (size_t)snprintf(req + n, cap - n, "Content-Type: %s\r\n", content_type);
    }
    if (headers_map && headers_map->type == OBJ_MAP) {
        for (int i = 0; i < headers_map->as.map.count; i++) {
            Object* v = headers_map->as.map.values[i];
            const char* vs = v && v->type == OBJ_STRING ? v->as.string_val : object_to_display_string(v);
            /* header injection guard */
            int safe = 1;
            for (const char* c = vs; *c; c++) if (*c == '\r' || *c == '\n') safe = 0;
            if (safe) {
                n += (size_t)snprintf(req + n, cap - n, "%s: %s\r\n", headers_map->as.map.keys[i], vs);
            }
            if (v && v->type != OBJ_STRING) free((char*)vs);
        }
    }
    n += (size_t)snprintf(req + n, cap - n, "\r\n");
    if (body && *body) {
        memcpy(req + n, body, strlen(body));
        n += strlen(body);
    }

    int send_ok = 1;
#ifdef MZ_HAVE_OPENSSL
    if (ssl) {
        int total = 0, r;
        while (total < (int)n) {
            r = mz_tls_write(ssl, req + total, (int)(n - (size_t)total));
            if (r <= 0) { send_ok = 0; break; }
            total += r;
        }
    } else
#endif
    {
        send_ok = send_all(fd, req, n);
    }
    free(req);
    if (!send_ok) {
#ifdef MZ_HAVE_OPENSSL
        if (ssl) client_tls_free(ssl);
#endif
        close(fd);
        snprintf(errbuf, sizeof(errbuf), "send failed: %s", client_errno_message(errno));
        return client_error_map(errbuf);
    }

    char* raw = NULL;
    size_t raw_len = 0;
#ifdef MZ_HAVE_OPENSSL
    if (!client_read_all(fd, ssl, total_timeout, &raw, &raw_len, errbuf, sizeof(errbuf))) {
        if (ssl) client_tls_free(ssl);
#else
    if (!client_read_all(fd, NULL, total_timeout, &raw, &raw_len, errbuf, sizeof(errbuf))) {
#endif
        close(fd);
        return client_error_map(errbuf);
    }
#ifdef MZ_HAVE_OPENSSL
    if (ssl) client_tls_free(ssl);
#endif
    close(fd);

    /* parse status */
    ClientResponse cr;
    memset(&cr, 0, sizeof(cr));
    char* sep = strstr(raw, "\r\n\r\n");
    size_t head_len;
    const char* body_start;
    if (sep) {
        head_len = (size_t)(sep - raw);
        body_start = sep + 4;
    } else {
        head_len = raw_len;
        body_start = raw + raw_len;
    }
    int status = 0;
    sscanf(raw, "HTTP/%*d.%*d %d", &status);
    cr.status = status;

    /* headers map */
    Object* headers = object_map_new();
    char* head = static_cast<char*>(malloc(head_len + 1));
    memcpy(head, raw, head_len);
    head[head_len] = 0;
    char* save = NULL;
    for (char* line = strtok_r(head, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        char* colon2 = strchr(line, ':');
        if (!colon2) continue;
        *colon2 = 0;
        char* val = colon2 + 1;
        while (*val == ' ') val++;
        map_set(headers, line, object_string_new(val));
    }
    free(head);
    cr.headers = headers;

    /* body (handle chunked) */
    Object* te = map_get(headers, "Transfer-Encoding");
    int chunked = te && te->type == OBJ_STRING && strstr(te->as.string_val, "chunked");
    if (chunked) {
        size_t dl = 0;
        cr.body = dechunk(body_start, &dl);
        cr.body_len = dl;
    } else {
        size_t blen = raw_len - (size_t)(body_start - raw);
        cr.body = static_cast<char*>(malloc(blen + 1));
        memcpy(cr.body, body_start, blen);
        cr.body[blen] = 0;
        cr.body_len = blen;
    }
    free(raw);

    /* A response without a parseable status line is a malformed transport
     * result, not a valid HTTP response. */
    if (cr.status <= 0) {
        client_response_free(&cr);
        return client_error_map("malformed HTTP response (no status line)");
    }

    Object* result = object_map_new();
    map_set(result, "ok", object_boolean_new(cr.status >= 200 && cr.status < 300));
    map_set(result, "status", object_int_new(cr.status));
    map_set(result, "error", object_string_new(""));
    map_set(result, "body", object_string_new(cr.body ? cr.body : ""));
    map_set(result, "headers", cr.headers);
    cr.headers = NULL;
    client_response_free(&cr);
    return result;
}

/* Back-compat wrapper with default timeouts. */
static Object* client_do(const char* method, const char* url, const char* body,
                         Object* headers_map, const char* content_type) {
    return client_do_ex(method, url, body, headers_map, content_type,
                        DEFAULT_CONNECT_TIMEOUT, DEFAULT_READ_TIMEOUT);
}

static Object* http_get_fn(Object* args) {
    const char* url = mz_arg_string(args, 0);
    if (!url) return mz_errorf("http.get(url[, headers]): url must be a string");
    Object* headers = mz_arg_map(args, 1);
    return client_do("GET", url, NULL, headers, NULL);
}

static Object* http_post_fn(Object* args) {
    const char* url = mz_arg_string(args, 0);
    if (!url) return mz_errorf("http.post(url[, body][, headers]): url must be a string");
    const char* body = mz_arg_string(args, 1);
    Object* headers = mz_arg_map(args, 2);
    if (!headers && mz_argc(args) >= 2) {
        /* second arg may be headers map when body omitted */
        Object* maybe = args->as.array.elements[1];
        if (maybe && maybe->type == OBJ_MAP) headers = maybe;
    }
    return client_do("POST", url, body ? body : "", headers, body ? "text/plain; charset=utf-8" : NULL);
}

static int mz_map_get_number(Object* map, const char* key, int fallback) {
    Object* v = map_get(map, key);
    if (!v) return fallback;
    if (v->type == OBJ_INT) return v->as.int_val;
    if (v->type == OBJ_FLOAT) return (int)v->as.float_val;
    return fallback;
}

static Object* http_request_fn(Object* args) {
    Object* spec = mz_arg_map(args, 0);
    if (!spec) return mz_errorf("http.request({method, url, headers, body}): expected a config map");
    char* method = mz_map_get_string(spec, "method");
    char* url = mz_map_get_string(spec, "url");
    char* body = mz_map_get_string(spec, "body");
    Object* headers = map_get(spec, "headers");
    if (!url) {
        free(method); free(url); free(body);
        return mz_errorf("http.request: 'url' is required");
    }
    /* method is optional and defaults to GET (matching the docs examples) */
    if (!method || !method[0]) {
        free(method);
        method = strdup("GET");
    }
    for (char* c = method; *c; c++) *c = (char)toupper((unsigned char)*c);
    int total_to = mz_map_get_number(spec, "timeout", DEFAULT_READ_TIMEOUT);
    int connect_to = mz_map_get_number(spec, "connect_timeout", DEFAULT_CONNECT_TIMEOUT);
    Object* result = client_do_ex(method, url, body ? body : "", headers,
                                  body ? "text/plain; charset=utf-8" : NULL,
                                  connect_to, total_to);
    free(method);
    free(url);
    free(body);
    return result;
}

Object* mz_http_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "get", object_builtin_new_fn("get", http_get_fn));
    env_set(menv, "post", object_builtin_new_fn("post", http_post_fn));
    env_set(menv, "request", object_builtin_new_fn("request", http_request_fn));
    return object_module_new("http", menv);
}

/* used by srv_static */
char* mz_fs_resolve_for(const char* base, const char* rel, char* errbuf, size_t errlen) {
    errbuf[0] = 0;
    if (strstr(rel, "..")) {
        snprintf(errbuf, errlen, "path traversal rejected: %s", rel);
        return NULL;
    }
    char cwd[PATH_MAX];
    if (base && base[0] == '/') {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", base, rel);
        char resolved[PATH_MAX];
        if (!realpath(full, resolved)) {
            /* allow non-existent: resolve parent */
            snprintf(errbuf, errlen, "cannot resolve path: %s", rel);
            return NULL;
        }
        return strdup(resolved);
    }
    if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, ".");
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s/%s/%s", cwd, base ? base : ".", rel);
    char resolved[PATH_MAX];
    if (!realpath(full, resolved)) {
        snprintf(errbuf, errlen, "cannot resolve path: %s", rel);
        return NULL;
    }
    return strdup(resolved);
}
