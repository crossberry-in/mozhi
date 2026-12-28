/*
 * mz_mzlib.h — MZLib registry client (https://mzlib.vercel.app).
 *
 * MZLib is the public package registry for Mozhi ("mz lib"). Its JSON
 * API (probed 2026-12, see docs/tera/MZLIB_API_NOTES.md):
 *
 *   GET /api/health          -> {"success":true,"data":{"service":"mz lib",
 *                                "counts":{...},"dataMode":"github",...}}
 *   GET /api/search?q=<q>    -> {"success":true,"data":[{package},...]}
 *   GET /api/packages/<name> -> {"success":true,"data":{package}} or
 *                               {"success":false,"error":{"code":
 *                               "NOT_FOUND",...}}
 *   POST /api/packages       -> NOT supported by the hosted registry
 *                               (documented missing API; `mz pkg publish`
 *                               reports this instead of assuming success)
 *
 * Package object schema (as served by /api/search):
 *   name, owner, fullName, version, description, author, license,
 *   category, categorySlug, tags[], verified, sample, type, install,
 *   stars, updatedAt, verifiedAt, manifestFile, files[], binaryOnlyMZX,
 *   module, abi, platforms[]
 *
 * Security: read-only GETs carry no Authorization header (the registry is
 * not GitHub-hosted); tokens are never sent to mzlib.vercel.app. The base
 * URL can be overridden with MOZHI_MZLIB_URL for hermetic tests.
 */
#ifndef MZ_MZLIB_H
#define MZ_MZLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed-buffer package record (no allocation, mirrors mz_rg.h style). */
typedef struct MzMzlibPackage {
    int found;                       /* 1 when the record is populated    */
    char name[128];
    char owner[128];
    char full_name[256];
    char version[64];
    char description[512];
    char install[512];
    char manifest_file[64];
    char category[64];
    int verified;                    /* registry-verified flag            */
    int abi;                         /* 0 when not a binary MZX package   */
    int binary_only;                 /* binaryOnlyMZX                     */
    char platforms[8][64];           /* declared artifact platforms       */
    int platform_count;
} MzMzlibPackage;

/* Registry base URL: $MOZHI_MZLIB_URL override, else
 * https://mzlib.vercel.app. The returned pointer stays valid until the
 * next call. */
const char* mz_mzlib_base(void);

/* Registry health probe. Returns 1 when the registry answered with
 * success:true. errbuf (may be NULL) carries a short reason on failure. */
int mz_mzlib_health(char* errbuf, size_t errlen);

/* Search the registry. Fills out[0..*count) (capped by max). Returns 1
 * when the search succeeded (*count may be 0), 0 on transport/parse
 * failure (errbuf set). */
int mz_mzlib_search(const char* query, MzMzlibPackage* out, int max,
                    int* count, char* errbuf, size_t errlen);

/* Look one package up by exact name. Returns 1 = found (*out filled),
 * 0 = registry answered "not found" (clean), -1 = transport/parse error
 * (errbuf set). */
int mz_mzlib_package(const char* name, MzMzlibPackage* out,
                     char* errbuf, size_t errlen);

/* Convenience: is `name` still available on the registry?
 * 1 = available (no such package), 0 = taken (*out filled when
 * non-NULL), -1 = registry unreachable (errbuf set). */
int mz_mzlib_name_available(const char* name, MzMzlibPackage* out,
                            char* errbuf, size_t errlen);

/* Submit registry metadata (JSON body) to the MZLib publish endpoint.
 * Returns the HTTP status code received (0 = no response; errbuf set).
 * A 404/405/308 status means the hosted registry does not implement the
 * publish API — callers must treat that as "documented missing API",
 * not as success (docs/tera/MZLIB_API_NOTES.md). */
int mz_mzlib_publish(const char* json_body, char** response_text,
                     char* errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif /* MZ_MZLIB_H */
