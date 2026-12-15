/*
 * mz_rg.h — multi-registry manager for the native interpreter CLI.
 *
 * Implements the `mz i rg` command surface shipped in 3.16.1 for the npm
 * launcher (npm/lib/rg.js), now available in the install.sh-delivered
 * interpreter binary as well:
 *
 *   mz i rg | mz rg                        help + configured registries
 *   mz i rg add <spec> | mz add rg <spec>  register a registry
 *   mz i rg list | mz rg list | mz i rg ls list configured registries
 *   mz i rg remove <name> [--force]        safe removal (RG4001)
 *   mz i rg update [name]                  refresh manifest caches
 *   mz i rg search <pkg>                   search across all registries
 *
 * `<spec>`: github <user>/<repo> (manifest mozhi-registry.json, --branch,
 * --path, --name), https://... URL, or a local ./directory.
 *
 * Freshness (3.17.0): manifests are cached-first within a 15-minute TTL
 * (resolve/search do zero HTTP requests while the cache is young);
 * `mz i rg update` always re-fetches. Falls back to the cached manifest
 * offline.
 *
 * Storage (shared with the npm launcher so both CLIs interop):
 *   ~/.mozhi/registries.json         registry list (mode 0600)
 *   ~/.mozhi/cache/registries/       per-registry manifest cache
 *   ~/.mozhi/auth.json               optional {"github": "<token>"} (0600)
 *   ~/.mozhi/libs/ + .mozhi-libs.json registry-relative single-file libs
 *
 * Tokens resolve $GITHUB_TOKEN -> $MOZHI_GH_TOKEN -> $GH_TOKEN ->
 * $MOZHI_GITHUB_TOKEN -> ~/.mozhi/auth.json and are attached only to
 * GitHub raw/api endpoints — never to user-configured URL registries,
 * never persisted into any repository, config file or output.
 *
 * Error codes: RG1001 usage, RG1002 duplicate, RG1003 unknown registry,
 * RG2001 network, RG2002 invalid JSON, RG2003 invalid manifest schema,
 * RG2004 manifest not found, RG3001 private/unauthorized, RG4001 unsafe
 * removal — rendered through the shared diagnostics engine with docs
 * URLs (mz explain RG3001 works).
 */
#ifndef MZ_RG_H
#define MZ_RG_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Route the `rg` command (argv[0] is the first argument AFTER "rg").
 * Returns the process exit code. */
int cmd_rg(int argc, char** argv);

/* Mirror the global CLI flags (--json/--color/--verbose) into the
 * registry manager's diagnostics; main calls this after parse_global_flags. */
void mz_rg_set_output_mode(int json_mode, int color_mode, int verbose);

/* Result codes for the resolver. */
#define MZ_RG_OK          0  /* entry found and filled                */
#define MZ_RG_NOT_FOUND  (-1) /* name is not in any registry (quiet)  */
#define MZ_RG_ERROR      1   /* all registries failed (diag rendered) */

/* A resolved registry entry (fixed buffers, no allocation). */
typedef struct MzRgEntry {
    char name[128];          /* package name                          */
    char kind[16];           /* "relative" | "release"                */
    char registry[128];      /* registry it came from                 */
    char registry_kind[16];  /* "github" | "url" | "local"            */
    char repo[256];          /* release: github slug ("user/repo")    */
    char branch[64];         /* github branch (default "main")        */
    char tag[128];          /* release: tag ("" = latest)             */
    char source[1024];       /* relative: path inside the registry    */
    char import_as[128];     /* relative: import alias (or name)      */
    char version[64];
    char url[1024];          /* url registries: base URL              */
    char dir[1024];          /* local registries: directory           */
    char subpath[256];
} MzRgEntry;

/* True when the word can be a package name handled by the registry
 * manager (^[A-Za-z_][A-Za-z0-9_-]*$ — superset of the installer's
 * lowercase-only valid_pkg_name, matching the npm launcher). */
int mz_rg_name_like(const char* word);

/* Resolve a bare package name across the default registry index and all
 * added registries (fresh manifests first, cached copies offline).
 * MZ_RG_OK fills *out; MZ_RG_ERROR has already rendered diagnostics. */
int mz_rg_resolve_bare(const char* name, MzRgEntry* out);

/* Fetch a registry-relative single-file package to a temp path (github
 * raw/API with token, direct read for local, plain fetch for URL).
 * Returns 0 and fills dest on success; on failure diagnostics are
 * rendered and -1 returned. */
int mz_rg_fetch_relative(const MzRgEntry* e, char* dest, size_t destcap,
                         char* errbuf, size_t errcap);

/* Install a registry-relative single-file lib: writes <alias>.mz into
 * ~/.mozhi/libs and records it in the libs ledger (~/.mozhi-libs.json)
 * so uninstall and `mz i rg remove` see it. Returns 0 and fills dest. */
int mz_rg_install_lib(const char* text, size_t textlen, const char* alias,
                      const char* version, const char* registry,
                      const char* source_label, char* dest, size_t destcap);

/* Fetch a release-tag package (<name>.mz.pkg.zip) for the entry, verify
 * it against the release checksums-sha256.txt when the release carries
 * one, and return the temp zip path plus the file's SHA-256 hex. */
int mz_rg_fetch_release(const MzRgEntry* e, const char* pkg_name,
                        char* dest, size_t destcap,
                        char* sha_hex, size_t shacap,
                        char* errbuf, size_t errcap);

/* Remove a ledger-recorded single-file lib (and its file). Returns 1 if
 * removed, 0 when the name is not in the ledger. global_scope selects
 * ~/.mozhi/libs (1) or ./.mozhi/libs (0). */
int mz_rg_uninstall_lib(const char* name, int global_scope);

/* Render ledger entries (one per line: "name  version  registry") into
 * buf for `mz list`. Returns the number of entries. */
int mz_rg_ledger_lines(int global_scope, char* buf, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* MZ_RG_H */
