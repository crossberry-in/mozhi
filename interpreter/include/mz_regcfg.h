/*
 * mz_regcfg.h — dynamic MZLib registry configuration (see mz_regcfg.cpp
 * for the contract).
 *
 * The registry the package manager talks to is configured by a small,
 * version-controlled JSON document in the mz-docs repository:
 *
 *   https://raw.githubusercontent.com/crossberry-in/mz-docs/main/registry.json
 *
 *   {
 *     "schema_version": 1,
 *     "registry": {
 *       "name": "MZLib",
 *       "package_url": "https://mzlib.vercel.app",
 *       "enabled": true,
 *       "default_publisher": "crossberry-in"
 *     }
 *   }
 *
 * Why a config file: the registry API base URL must never be hardcoded
 * into package operations. When MZLib moves to a new domain, only this
 * JSON changes — no client release, no recompile.
 *
 * Resolution order (first hit wins):
 *   1. $MOZHI_MZLIB_URL            — hermetic-test override of the API
 *                                    base (existing contract, unchanged)
 *   2. validated live config       — fetched from the bootstrap URL and
 *                                    schema/transport validated
 *   3. last known-good cache       — $MOZHI_HOME/cache/registry-config-
 *                                    validated.json, kept offline
 *   4. built-in default            — legacy https://mzlib.vercel.app so
 *                                    existing behavior never regresses
 *
 * Security: https only; scheme/host trust policy enforced before any
 * package operation uses the URL (see mz_regcfg.cpp). The config file
 * carries no credentials — public registry metadata only.
 */
#ifndef MZ_REGCFG_H
#define MZ_REGCFG_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed-buffer snapshot of the currently resolved configuration. */
typedef struct MzRegConfig {
    int loaded;                    /* 1 when a validated config is in effect */
    int from_cache;                /* 1 when served from the last-good cache */
    int schema_version;            /* 0 when the built-in default applies    */
    char name[64];                 /* registry.name ("MZLib")                */
    char package_url[256];         /* registry.package_url (https, trusted)  */
    char default_publisher[128];   /* official publisher namespace           */
    int enabled;                   /* registry.enabled (default true)        */
    char source[256];              /* where this configuration came from     */
    char fetched_at[40];           /* ISO-8601 stamp of the last fetch       */
} MzRegConfig;

/* Resolve the configuration once per process (cached in statics).
 * Returns 1 when a validated config (live or cached) is in effect,
 * 0 when only the built-in default applies (errbuf carries the reason
 * the live config was not used). Never throws. */
int mz_regcfg_resolve(char* errbuf, size_t errlen);

/* Force a network refresh of the bootstrap config, revalidate it and
 * update the last-known-good cache on success (mz registry refresh). */
int mz_regcfg_refresh(char* errbuf, size_t errlen);

/* Copy the current snapshot into out (safe for concurrent reads of
 * static storage; call mz_regcfg_resolve first). */
void mz_regcfg_snapshot(MzRegConfig* out);

/* Accessors (each calls mz_regcfg_resolve(NULL, 0) first). */
const char* mz_regcfg_base_url(void);        /* API base, no trailing '/' */
const char* mz_regcfg_publisher(void);       /* default official publisher */
const char* mz_regcfg_name(void);            /* registry display name      */
const char* mz_regcfg_source(void);          /* config provenance          */
const char* mz_regcfg_fetched_at(void);      /* last fetch timestamp       */
int mz_regcfg_enabled(void);                 /* 0 = registry ops disabled  */
int mz_regcfg_schema_version(void);          /* 0 = built-in default       */
int mz_regcfg_from_cache(void);              /* 1 = offline/cached config  */

/* Path of the last-known-good cache file (for mz registry show). */
const char* mz_regcfg_cache_path(void);

/* Validate an in-memory registry-config document. Returns 1 when valid.
 * On failure, errbuf carries a short reason (used by tests and by
 * 'mz registry verify'). out (may be NULL) receives the parsed fields. */
int mz_regcfg_validate(const char* text, MzRegConfig* out,
                       char* errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif /* MZ_REGCFG_H */
