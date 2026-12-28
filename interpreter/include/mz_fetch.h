/*
 * mz_fetch.h — shared HTTP layer for the native package manager.
 *
 * ONE curl-based fetch implementation used by both mz_rg (registry
 * manager) and mz_pkgman (installer), so token handling, timeouts,
 * size caps and caching behave identically everywhere (3.17.0):
 *
 *   - mz_fetch_token()       GitHub token chain (env vars, then
 *                            ~/.mozhi/auth.json, mode-checked)
 *   - mz_fetch_github_url()  canonical API / raw / download base URLs,
 *                            overridable for hermetic tests and
 *                            enterprise proxies
 *   - mz_fetch_url()         one curl child (no shell); optional
 *                            Authorization on GitHub-hosted URLs only,
 *                            Accept header, timeout, size cap, HTTP code
 *   - mz_fetch_text()        mz_fetch_url into a temp file -> string
 *   - mz_fetch_cached()      cache-first text with TTL + stale-offline
 *                            fallback ($MOZHI_HOME/cache/http/<key>)
 *   - mz_fetch_file()        download with live TUI progress; skips the
 *                            HEAD probe when the total size is known
 *                            (release asset metadata)
 *   - mz_fetch_pair()        two independent downloads in parallel when
 *                            safe (read-only, distinct temp destinations)
 *
 * Security rules (unchanged from 3.16.x):
 *   - Authorization headers are attached ONLY to GitHub api/raw/download
 *     endpoints, never to user-configured URL registries.
 *   - Tokens never appear on a command line, in a config file or in
 *     output; the curl header file is written 0600 and unlinked.
 *   - execvp only, never a shell.
 */
#ifndef MZ_FETCH_H
#define MZ_FETCH_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Options for one fetch. Zero-initialize for defaults. */
typedef struct MzFetchOpts {
    const char* accept;      /* Accept: header (NULL = none)          */
    int max_time_sec;        /* curl --max-time (0 = 30)              */
    unsigned long long max_bytes; /* --max-filesize (0 = 64 MiB)      */
    int no_token;            /* never attach Authorization            */
} MzFetchOpts;

/* Result of one fetch. */
typedef struct MzFetchResult {
    int http_code;           /* 0 when no response was received       */
    int curl_exit;           /* curl process exit code                */
    char net_err[192];       /* human-readable transport error or ""  */
} MzFetchResult;

/* --- token resolution ------------------------------------------------ */

/* GitHub token: $GITHUB_TOKEN -> $MOZHI_GH_TOKEN -> $GH_TOKEN ->
 * $MOZHI_GITHUB_TOKEN -> {"github": "..."} in ~/.mozhi/auth.json (mode
 * 0600 enforced with a warning). *source ("env"/"auth.json") may be NULL. */
const char* mz_fetch_token(char* buf, size_t cap, const char** source);

/* 1 when Authorization may be attached to this URL (GitHub api/raw/
 * download hosts, including the MOZHI_GH_API / MOZHI_GH_RAW /
 * MOZHI_GH_DOWNLOAD overrides). */
int mz_fetch_url_is_github(const char* url);

/* Canonical GitHub base URLs (trailing slash stripped). The returned
 * pointer stays valid until the next call. */
const char* mz_fetch_github_api(void);     /* default api.github.com   */
const char* mz_fetch_github_raw(void);     /* raw.githubusercontent.com*/
const char* mz_fetch_github_download(void);/* github.com (release dl)  */

/* --- single fetches -------------------------------------------------- */

/* Download `url` to `dest` (created/truncated). Returns 1 on a 2xx.
 * `opts` may be NULL. Diagnostics: result->net_err. */
int mz_fetch_url(const char* url, const char* dest, const MzFetchOpts* opts,
                 MzFetchResult* result);

/* Fetch a small text body (manifest, JSON). Returns 1 on 2xx and fills
 * *text_out (capped). */
int mz_fetch_text(const char* url, unsigned long long cap, const char* accept,
                  char** text_out, MzFetchResult* result);

/* Issue an HTTP request with an explicit method and body (POST/PUT —
 * used by `mz pkg publish` for GitHub release creation/asset upload and
 * for MZLib registry metadata submission). The body is written to a
 * 0600 temp file and handed to curl as --data-binary @file; the
 * Authorization header follows the same GitHub-hosted-only rule as
 * GETs (never attached to other hosts). Returns 1 when a real HTTP
 * response was received (any status — callers inspect http_code; 2xx
 * is NOT implied), and fills *text_out (capped) when cap > 0. */
int mz_fetch_request(const char* method, const char* url,
                     const char* body, size_t body_len,
                     const char* content_type, const char* accept,
                     unsigned long long cap, char** text_out,
                     MzFetchResult* result);

/* --- TTL text cache -------------------------------------------------- */

/* Cache-first text fetch with expiration (3.17.0: fewer HTTP requests).
 *   fresh cache (age < ttl)      -> 1, *from_cache = 2 (no network)
 *   no/stale cache -> network    -> 1, *from_cache = 0 (cache refreshed)
 *   network fails, stale exists  -> 1, *from_cache = 1 (stale used)
 *   neither network nor cache    -> 0 (*from_cache = 0, result set)
 * key is a cache slot name ("release/<slug>", "manifest/<slug>@<ref>").
 * accept may be NULL; cap bounds both the stored and returned text. */
int mz_fetch_cached(const char* url, const char* key, long ttl_sec,
                    unsigned long long cap, const char* accept,
                    char** text_out, int* from_cache, MzFetchResult* result);

/* --- file downloads --------------------------------------------------- */

/* Download a file with the interactive progress bar (mz_ttyui). When
 * `total_bytes > 0` the caller already knows the size (release asset
 * metadata) and the extra HEAD probe request is skipped. label may be
 * NULL for a quiet download. */
int mz_fetch_file(const char* url, const char* dest, const MzFetchOpts* opts,
                  const char* label, unsigned long long total_bytes,
                  MzFetchResult* result);

/* Download two INDEPENDENT files in parallel (two curl children, each
 * reading a distinct URL and writing a distinct temp destination — no
 * shared state, both read-only). Falls back to sequential when fork is
 * unavailable. Each return value follows mz_fetch_url. */
int mz_fetch_pair(const char* url_a, const char* dest_a,
                  const char* url_b, const char* dest_b,
                  const MzFetchOpts* opts, const char* label_a,
                  unsigned long long total_a, const char* label_b,
                  MzFetchResult* result_a, MzFetchResult* result_b);

/* Process exit code conventions for callers (kept here so every suite
 * reports the same numbers). */
#define MZ_FETCH_OK      0
#define MZ_FETCH_ERR_NET 1

#ifdef __cplusplus
}
#endif
#endif /* MZ_FETCH_H */
