/*
 * mz_diag_ai.cpp — Free anonymous "AI Diagnosis" for Mozhi errors.
 *
 * Implementation notes:
 *  - The default endpoint is a verified, keyless, anonymous HTTPS
 *    service with an OpenAI-compatible chat schema. The adapter only
 *    depends on that HTTP shape, and the endpoint can be replaced via
 *    MOZHI_AI_ENDPOINT (maintenance/self-hosting/testing).
 *  - HTTPS via OpenSSL when compiled with -DMZ_HAVE_OPENSSL. Without
 *    TLS support the feature reports NO_TLS and the CLI falls back to
 *    local-only diagnosis (spec-compliant behavior).
 *  - Plain http:// is accepted only for loopback endpoints (tests).
 *  - Responses are validated (HTTP 200, expected JSON shape, non-empty
 *    content) and capped at cfg->max_response bytes.
 *  - No provider or model names are ever surfaced to users; the only
 *    user-visible branding is "AI Diagnosis".
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#endif
#include "mz_diag_ai.h"
#include "mz_version.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>   /* strncasecmp */
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <sys/time.h>  /* struct timeval (musl does not pull it in transitively) */
#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#ifdef MZ_HAVE_OPENSSL
#include "mz_tls.h"  /* lazy TLS loader: libssl/libcrypto dlopen'd on first use */
#endif

#define MZ_AI_DEFAULT_TIMEOUT_MS 20000
#define MZ_AI_DEFAULT_MAX_RESPONSE (256 * 1024)
#define MZ_AI_DEFAULT_MAX_CONTEXT 1200

const char* mz_ai_default_endpoint(void) {
    /* Verified anonymously reachable (no key, no account, no payment),
     * OpenAI-compatible chat schema (re-verified 2026-10-26: system+user
     * messages, non-streaming JSON, HTTP 400 on unknown model). Kept in
     * one place so the CLI can document and tests can override it. */
    return "https://blockrun.ai/api/v1/chat/completions";
}

const char* mz_ai_default_model(void) {
    /* Model id sent in the request body of the default endpoint.
     * Overridable via MOZHI_AI_MODEL (maintenance/self-hosting). */
    return "nvidia/gpt-oss-20b";
}

void mz_ai_config_init(MZAiConfig* cfg, int flag_no_ai, int flag_ai) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->timeout_ms = MZ_AI_DEFAULT_TIMEOUT_MS;
    cfg->max_response = MZ_AI_DEFAULT_MAX_RESPONSE;
    cfg->max_context = MZ_AI_DEFAULT_MAX_CONTEXT;
    snprintf(cfg->endpoint, sizeof(cfg->endpoint), "%s", mz_ai_default_endpoint());
    snprintf(cfg->model, sizeof(cfg->model), "%s", mz_ai_default_model());

    const char* ep = getenv("MOZHI_AI_ENDPOINT");
    if (ep && ep[0]) {
        snprintf(cfg->endpoint, sizeof(cfg->endpoint), "%s", ep);
        cfg->endpoint_from_env = 1;
    }
    const char* mdl = getenv("MOZHI_AI_MODEL");
    if (mdl && mdl[0]) {
        snprintf(cfg->model, sizeof(cfg->model), "%s", mdl);
        cfg->model_from_env = 1;
    }
    const char* t = getenv("MOZHI_AI_TIMEOUT_MS");
    if (t && atoi(t) >= 500) cfg->timeout_ms = atoi(t) > 60000 ? 60000 : atoi(t);
    const char* mc = getenv("MOZHI_AI_MAX_CONTEXT");
    if (mc && atoi(mc) >= 200) cfg->max_context = (size_t)atoi(mc) > 8000 ? 8000 : (size_t)atoi(mc);

    /* Precedence: MOZHI_NO_AI=1 (strongest) > --no-ai > --ai / MOZHI_AI=1.
     * Default: enabled (non-interactive runs skip it at the call site). */
    cfg->enabled = 1;
    if (getenv("MOZHI_NO_AI")) {
        cfg->enabled = 0;
    } else if (flag_no_ai) {
        cfg->enabled = 0;
    } else if (flag_ai || getenv("MOZHI_AI")) {
        cfg->enabled = 1;
    }
}

const char* mz_ai_status_reason(MZAiStatus st) {
    switch (st) {
        case MZ_AI_OK:           return "ok";
        case MZ_AI_DISABLED:     return "AI Diagnosis is disabled (enable with --ai or unset MOZHI_NO_AI)";
        case MZ_AI_NO_TLS:       return "this build has no TLS support, so the service cannot be reached securely";
        case MZ_AI_NETWORK:      return "the diagnosis service could not be reached (network/DNS/TLS)";
        case MZ_AI_TIMEOUT:      return "the diagnosis service did not respond in time";
        case MZ_AI_RATE_LIMITED: return "the free diagnosis service is rate-limited right now; retry in a moment, or re-run with --no-ai to skip it";
        case MZ_AI_BAD_RESPONSE: return "the diagnosis service returned an unusable response";
        case MZ_AI_TOO_LARGE:    return "the diagnosis response exceeded the safety size limit";
    }
    return "unknown failure";
}

/* ---------------- secret scrubbing ---------------- */

static int matches_at(const char* s, const char* lit) {
    return strncmp(s, lit, strlen(lit)) == 0;
}

static int is_secret_alnum(char c) {
    return isalnum((unsigned char)c) || c == '_' || c == '-';
}

char* mz_ai_scrub_secrets(const char* text) {
    if (!text) text = "";
    size_t cap = strlen(text) + 32;
    char* out = static_cast<char*>(malloc(cap));
    size_t o = 0;
    for (const char* p = text; *p; ) {
        /* known token shapes: provider prefixes, GitHub/npm/Slack/AWS, Bearer */
        if (matches_at(p, "sk-") || matches_at(p, "sk_") ||
            matches_at(p, "ghp_") || matches_at(p, "gho_") ||
            matches_at(p, "ghu_") || matches_at(p, "ghs_") ||
            matches_at(p, "github_pat_") ||
            matches_at(p, "npm_") || matches_at(p, "xoxb-") ||
            matches_at(p, "xoxp-") || matches_at(p, "xoxa-") ||
            matches_at(p, "AKIA") || matches_at(p, "Bearer ")) {
            const char* q = p;
            if (matches_at(p, "AKIA")) q = p + 4;
            else if (matches_at(p, "Bearer ")) q = p + 7;
            else if (matches_at(p, "github_pat_")) q = p + 11;
            else q = p + 4;
            while (*q && is_secret_alnum(*q)) q++;
            if (q > p + 6) { /* plausible token length */
                memcpy(out + o, "[REDACTED]", 10);
                o += 10;
                p = q;
                continue;
            }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
    return out;
}

/* ---------------- context builder ---------------- */

char* mz_ai_build_context(const MZAiConfig* cfg, const MZDiagnostics* d) {
    size_t cap = 2048 + cfg->max_context;
    char* buf = static_cast<char*>(malloc(cap));
    size_t o = 0;

    o += (size_t)snprintf(buf + o, cap - o,
        "{\"language\":\"Mozhi\",\"version\":\"" MOZHI_VERSION "\",\"errors\":[");
    int first = 1;
    int included = 0;
    for (int i = 0; i < d->count && included < 4; i++) {
        const MZDiagnostic* it = &d->items[i];
        if (it->suppressed || it->severity != MZ_SEV_ERROR) continue;
        char* title = mz_diag_json_escape(it->title);
        char* reason = mz_diag_json_escape(it->reason);
        char* help = mz_diag_json_escape(it->help);
        char* file = mz_diag_json_escape(it->file);
        if (!first) buf[o++] = ',';
        first = 0;
        o += (size_t)snprintf(buf + o, cap - o,
            "{\"code\":\"%s\",\"message\":\"%s\",\"reason\":\"%s\",\"help\":\"%s\","
            "\"file\":\"%s\",\"line\":%d,\"column\":%d}",
            it->code, title, reason, help, file,
            it->line, it->column > 0 ? it->column : 1);
        free(title); free(reason); free(help); free(file);
        included++;
    }
    o += (size_t)snprintf(buf + o, cap - o, "],\"source\":");

    /* minimal source context: the offending lines only */
    char* src_esc = NULL;
    if (d->source && d->count > 0) {
        /* find first error line; include a couple of lines around it */
        int line = 0;
        for (int i = 0; i < d->count; i++) {
            if (!d->items[i].suppressed && d->items[i].severity == MZ_SEV_ERROR &&
                d->items[i].line > 0) { line = d->items[i].line; break; }
        }
        char snippet[4096];
        size_t so = 0;
        if (line > 0) {
            const char* p = d->source;
            int cur = 1;
            while (p && *p && cur < line - 1) { const char* nl = strchr(p, '\n'); if (!nl) break; p = nl + 1; cur++; }
            for (int k = 0; k < 3 && p && *p && so < sizeof(snippet) - 4; k++) {
                const char* nl = strchr(p, '\n');
                int len = nl ? (int)(nl - p) : (int)strlen(p);
                if (len > 200) len = 200;
                if (so + (size_t)len + 1 >= sizeof(snippet)) break;
                memcpy(snippet + so, p, (size_t)len);
                so += (size_t)len;
                snippet[so++] = '\n';
                if (!nl) break;
                p = nl + 1;
            }
        }
        snippet[so] = 0;
        char* scrubbed = mz_ai_scrub_secrets(snippet);
        /* trim to max_context bytes */
        size_t sl = strlen(scrubbed);
        if (sl > cfg->max_context) {
            scrubbed[cfg->max_context] = 0;
            sl = cfg->max_context;
        }
        src_esc = mz_diag_json_escape(scrubbed);
        free(scrubbed);
    }
    if (src_esc) {
        o += (size_t)snprintf(buf + o, cap - o, "\"%s\"}", src_esc);
        free(src_esc);
    } else {
        o += (size_t)snprintf(buf + o, cap - o, "null}");
    }
    buf[o] = 0;
    return buf;
}

/* ---------------- tiny JSON field extraction ---------------- */

/* Extract "content" of the first choices[0].message object.
 * Returns malloc'd unescaped text or NULL. */
static char* json_extract_message_content(const char* json) {
    const char* choices = strstr(json, "\"choices\"");
    if (!choices) return NULL;
    const char* msg = strstr(choices, "\"message\"");
    if (!msg) return NULL;
    const char* content = strstr(msg, "\"content\"");
    if (!content) return NULL;
    content = strchr(content + 9, '"');
    if (!content) return NULL;
    content++;
    size_t cap = 1024;
    char* out = static_cast<char*>(malloc(cap));
    size_t o = 0;
    for (const char* p = content; *p; ) {
        if (*p == '"') break;
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            switch (*p) {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                case '"': c = '"'; break;
                case '\\': c = '\\'; break;
                case '/': c = '/'; break;
                case 'u': {
                    if (isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) &&
                        isxdigit((unsigned char)p[3]) && isxdigit((unsigned char)p[4])) {
                        char hex[5] = { p[1], p[2], p[3], p[4], 0 };
                        unsigned cp = (unsigned)strtoul(hex, NULL, 16);
                        /* UTF-8 encode (BMP only) */
                        if (cp >= 0x80) {
                            if (o + 4 >= cap) { cap *= 2; out = static_cast<char*>(realloc(out, cap)); }
                            if (cp < 0x800) { out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
                            else { out[o++] = (char)(0xE0 | (cp >> 12)); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
                            p += 4;
                            break;
                        }
                        c = (char)cp;
                        p += 4;
                        break;
                    }
                    c = *p;
                    break;
                }
                default: c = *p; break;
            }
            p++;
        } else {
            p++;
        }
        if (o + 4 >= cap) { cap *= 2; out = static_cast<char*>(realloc(out, cap)); }
        out[o++] = c;
    }
    out[o] = 0;
    /* trim whitespace */
    size_t start = 0;
    while (start < o && isspace((unsigned char)out[start])) start++;
    size_t end = o;
    while (end > start && isspace((unsigned char)out[end - 1])) end--;
    memmove(out, out + start, end - start);
    out[end - start] = 0;
    return out;
}

/* ---------------- HTTP(S) transport ---------------- */

static void alarm_handler(int sig) { (void)sig; }

typedef struct {
    int status_code;
    char* body;         /* malloc'd (decoded) */
    size_t body_len;
} HttpResult;

/* minimal chunked-transfer decoder */
static void decode_chunked(char* body, size_t* len) {
    char* out = body;
    size_t o = 0;
    char* p = body;
    while (*p) {
        char* endp = NULL;
        long sz = strtol(p, &endp, 16);
        if (endp == p || sz < 0) break;
        p = endp;
        while (*p == '\r' || *p == '\n') p++;
        if (sz == 0) break;
        if ((size_t)(p - body) + (size_t)sz > *len) break;
        memmove(out + o, p, (size_t)sz);
        o += (size_t)sz;
        p += sz;
        while (*p == '\r' || *p == '\n') p++;
    }
    out[o] = 0;
    *len = o;
}

static HttpResult http_post(const MZAiConfig* cfg, const char* body) {
    HttpResult res = { 0, NULL, 0 };
    char host[256] = { 0 };
    char path[512] = { 0 };
    int port = 443;
    int is_tls = 1;
    const char* u = cfg->endpoint;
    int loopback = 0;

    if (strncmp(u, "http://", 7) == 0) {
        u += 7; is_tls = 0; port = 80;
    } else if (strncmp(u, "https://", 8) == 0) {
        u += 8;
    } else {
        return res;
    }
    const char* slash = strchr(u, '/');
    size_t hlen = slash ? (size_t)(slash - u) : strlen(u);
    if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
    memcpy(host, u, hlen);
    snprintf(path, sizeof(path), "%s", slash ? slash : "/");
    char* colon = strchr(host, ':');
    if (colon) { *colon = 0; port = atoi(colon + 1); }
    if (!host[0]) return res;

    /* privacy rule: plain HTTP only for loopback (test endpoints) */
    if (!is_tls) {
        loopback = strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0 ||
                   strcmp(host, "[::1]") == 0 || strcmp(host, "::1") == 0;
        if (!loopback) return res; /* refuse: privacy requires HTTPS off-host */
    }

    struct hostent* he = gethostbyname(host);
    if (!he || !he->h_addr_list[0]) return res;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return res;

    int sec = cfg->timeout_ms / 1000 + 1;
    struct timeval tv = { sec, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    /* overall watchdog so nothing can block forever */
    struct sigaction sa, oldsa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = alarm_handler;
    sigaction(SIGALRM, &sa, &oldsa);
    alarm((unsigned int)sec);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    memcpy(&addr.sin_addr, he->h_addr_list[0], (size_t)he->h_length);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        alarm(0);
        sigaction(SIGALRM, &oldsa, NULL);
        return res;
    }

    size_t blen = strlen(body);
#ifdef MZ_HAVE_OPENSSL
    SSL_CTX* ssl_ctx = NULL;
    SSL* ssl = NULL;
    if (is_tls) {
        if (mz_tls_init() != 0) { /* TLS libraries absent at runtime: no-TLS behavior */
            close(fd); alarm(0); sigaction(SIGALRM, &oldsa, NULL); return res;
        }
        ssl_ctx = mz_tls_CTX_new(mz_tls_client_method());
        if (!ssl_ctx) { close(fd); alarm(0); sigaction(SIGALRM, &oldsa, NULL); return res; }
        mz_tls_CTX_set_verify(ssl_ctx, MZ_TLS_VERIFY_PEER, NULL);
        mz_tls_CTX_set_default_verify_paths(ssl_ctx);
        ssl = mz_tls_new(ssl_ctx);
        if (!ssl || mz_tls_set_fd(ssl, fd) != 1 ||
            mz_tls_set_tlsext_host_name(ssl, host) != 1 ||
            mz_tls_set1_host(ssl, host) != 1 || mz_tls_connect(ssl) != 1) {
            if (ssl) mz_tls_free(ssl);
            mz_tls_CTX_free(ssl_ctx);
            close(fd);
            alarm(0);
            sigaction(SIGALRM, &oldsa, NULL);
            return res;
        }
    }
#define MZ_SEND(b, n) (is_tls ? mz_tls_write(ssl, b, (int)(n)) : (int)send(fd, b, n, 0))
#define MZ_RECV(b, n) (is_tls ? mz_tls_read(ssl, b, (int)(n)) : (int)recv(fd, b, n, 0))
#else
    if (is_tls) { close(fd); return res; } /* no TLS in this build */
#define MZ_SEND(b, n) (int)send(fd, b, n, 0)
#define MZ_RECV(b, n) (int)recv(fd, b, n, 0)
#endif

    char* req = static_cast<char*>(malloc(2048 + blen));
    int rn = snprintf(req, 2048 + blen,
        "POST %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "User-Agent: Mozhi/" MOZHI_VERSION "\r\n"
        "Accept: application/json\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "\r\n%s", path, host, blen, body);
    int sent = MZ_SEND(req, (size_t)rn);
    free(req);
    { // Keep initialized locals out of the goto cleanup scope.
    if (sent <= 0) goto fail;

    size_t cap = 64 * 1024, len = 0;
    char* raw = static_cast<char*>(malloc(cap));
    for (;;) {
        if (len + 8192 > cap) {
            if (cap >= cfg->max_response + 8192) { free(raw); goto fail_too_large; }
            cap *= 2;
            raw = static_cast<char*>(realloc(raw, cap));
        }
        int r = MZ_RECV(raw + len, 8192);
        if (r <= 0) break;
        len += (size_t)r;
        if (len > cfg->max_response + 8192) { free(raw); goto fail_too_large; }
    }
    raw[len] = 0;
    alarm(0);
    sigaction(SIGALRM, &oldsa, NULL);
#ifdef MZ_HAVE_OPENSSL
    if (is_tls) { mz_tls_free(ssl); mz_tls_CTX_free(ssl_ctx); }
#endif
    close(fd);

    /* parse status line + split headers/body */
    char* sp = strstr(raw, "\r\n\r\n");
    int hlen2 = sp ? (int)(sp - raw) : 0;
    char* bodyp = sp ? sp + 4 : raw;
    res.status_code = 0;
    if (hlen2 > 12 && strncmp(raw, "HTTP/1.", 7) == 0) {
        const char* codep = raw + 9;
        res.status_code = atoi(codep);
    }
    if (getenv("MZ_AI_DEBUG")) {
        fprintf(stderr, "[ai-debug] status=%d len=%zu body[:300]=%.*s\n",
                res.status_code, len, (int)(len > 300 ? 300 : len), raw);
    }
    if (res.status_code == 429 || res.status_code == 402) {
        /* 429 (and 402, used by some free tiers) mean the anonymous
         * request quota is exhausted for now — see Retry-After. */
        free(raw);
        res.status_code = 429;
        return res;
    }
    if (res.status_code != 200) { free(raw); res.status_code = res.status_code ? res.status_code : 0; return res; }

    /* un-chunk if needed */
    {
        size_t blen2 = len - (size_t)(bodyp - raw);
        int chunked = 0;
        for (int i = 0; i + 27 < hlen2; i++) {
            if (strncasecmp(raw + i, "transfer-encoding:", 18) == 0) {
                const char* v = raw + i + 18;
                while (v < raw + hlen2 && (*v == ' ' || *v == '\t')) v++;
                if (strncasecmp(v, "chunked", 7) == 0) chunked = 1;
                break;
            }
        }
        if (chunked) decode_chunked(bodyp, &blen2);
        res.body = static_cast<char*>(malloc(blen2 + 1));
        memcpy(res.body, bodyp, blen2);
        res.body[blen2] = 0;
        res.body_len = blen2;
    }
    free(raw);
    return res;

    }
fail_too_large:
    res.status_code = -1;
    alarm(0);
    sigaction(SIGALRM, &oldsa, NULL);
#ifdef MZ_HAVE_OPENSSL
    if (is_tls) { mz_tls_free(ssl); mz_tls_CTX_free(ssl_ctx); }
#endif
    close(fd);
    return res;

fail:
    alarm(0);
    sigaction(SIGALRM, &oldsa, NULL);
#ifdef MZ_HAVE_OPENSSL
    if (is_tls) { mz_tls_free(ssl); mz_tls_CTX_free(ssl_ctx); }
#endif
    close(fd);
    return res;
}

/* ---------------- public entry point ---------------- */

MZAiStatus mz_ai_diagnose(const MZAiConfig* cfg, const char* context_json,
                          char** out_suggestion, char* errbuf, size_t errbuf_len) {
    if (out_suggestion) *out_suggestion = NULL;
    if (errbuf && errbuf_len) errbuf[0] = 0;
    if (!cfg->enabled) return MZ_AI_DISABLED;

#ifndef MZ_HAVE_OPENSSL
    if (strncmp(cfg->endpoint, "https://", 8) == 0) {
        /* no TLS in this build: cannot reach the HTTPS endpoint securely */
        return MZ_AI_NO_TLS;
    }
#endif

    /* request payload: system prompt + minimal context */
    char* ctx = mz_ai_scrub_secrets(context_json);
    char* model_esc = mz_diag_json_escape(cfg->model);
    size_t cap = strlen(ctx) + strlen(model_esc) + 1024;
    char* payload = static_cast<char*>(malloc(cap));
    snprintf(payload, cap,
        "{\"model\":\"%s\","
        "\"messages\":["
        "{\"role\":\"system\",\"content\":\"You are the AI Diagnosis assistant for the Mozhi programming language (C-style syntax: fn, {}, echo(), bare keyword imports like 'import math', '**' for exponentiation). Given error diagnostics and a source snippet, reply with 1-3 short sentences: what the error means and exactly how to fix it. Plain text only. Never invent language features.\"},"
        "{\"role\":\"user\",\"content\":\"",
        model_esc);
    free(model_esc);
    char* esc_ctx = mz_diag_json_escape(ctx);
    free(ctx);
    if (strlen(payload) + strlen(esc_ctx) + 64 >= cap) {
        cap = strlen(payload) + strlen(esc_ctx) + 128;
        payload = static_cast<char*>(realloc(payload, cap));
    }
    strcat(payload, esc_ctx);
    strcat(payload, "\"}]}");
    free(esc_ctx);

    HttpResult res = http_post(cfg, payload);
    free(payload);

    if (res.status_code == 0) return MZ_AI_NETWORK;
    if (res.status_code == 429) return MZ_AI_RATE_LIMITED;
    if (res.status_code == -1) return MZ_AI_TOO_LARGE;
    if (res.status_code != 200) return MZ_AI_BAD_RESPONSE;
    if (!res.body) return MZ_AI_BAD_RESPONSE;

    char* content = json_extract_message_content(res.body);
    free(res.body);
    if (!content || !content[0]) {
        free(content);
        return MZ_AI_BAD_RESPONSE;
    }
    /* sanity cap on suggestion size */
    if (strlen(content) > 8192) content[8192] = 0;
    if (out_suggestion) *out_suggestion = content;
    else free(content);
    return MZ_AI_OK;
}

/* ---------------- rendering ---------------- */

static void wrap_text(FILE* out, const char* text, int width, const char* indent) {
    int col = (int)strlen(indent);
    const char* p = text;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t seglen = nl ? (size_t)(nl - p) : strlen(p);
        /* word wrap by spaces */
        size_t start = 0;
        while (start < seglen) {
            size_t take = seglen - start;
            if ((int)take > width - col) {
                size_t limit = (size_t)(width - col);
                take = limit;
                while (take > 0 && p[start + take - 1] != ' ') take--;
                if (take == 0) take = limit;
            }
            fwrite(p + start, 1, take, out);
            start += take;
            col += (int)take;
            if (start < seglen) {
                while (start < seglen && p[start] == ' ') start++;
                fprintf(out, "\n%s", indent);
                col = (int)strlen(indent);
            }
        }
        if (nl) { fprintf(out, "\n%s", indent); col = (int)strlen(indent); p = nl + 1; }
        else break;
    }
}

void mz_ai_render_block(FILE* out, const MZAiConfig* cfg, MZAiStatus st,
                        const char* suggestion, const char* errbuf, int color) {
    if (st == MZ_AI_DISABLED) return;
    const char* dim = color ? "\x1b[2m" : "";
    const char* cyan = color ? "\x1b[1;36m" : "";
    const char* reset = color ? "\x1b[0m" : "";
    (void)dim;
    int width = 100;
    const char* wenv = getenv("MOZHI_DIAG_WIDTH");
    if (wenv && atoi(wenv) > 20) width = atoi(wenv);

    fprintf(out, "%s\xe2\x94\x80\xe2\x94\x80 AI Diagnosis "
            "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80"
            "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80"
            "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80"
            "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80%s\n",
            cyan, reset);

    if (st == MZ_AI_OK && suggestion && suggestion[0]) {
        wrap_text(out, suggestion, width, " ");
        fprintf(out, "\n%sNote: AI-generated suggestion — may be wrong; the local "
                "diagnosis above is authoritative.%s\n", dim, reset);
    } else {
        fprintf(out, " AI Diagnosis unavailable: %s\n", mz_ai_status_reason(st));
        if (errbuf && errbuf[0]) fprintf(out, " detail: %s\n", errbuf);
        fprintf(out, "%s Local diagnosis above is unaffected. "
                "Browse all error codes at %s%s\n",
                dim, mz_diag_docs_base(), reset);
    }
}
