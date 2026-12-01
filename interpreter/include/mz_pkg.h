/*
 * mz_pkg.h — installed-package resolution for `import`.
 *
 * Packages installed by the `mz install` command (npm launcher) live in
 * package directories that contain a `mozhi.toml` or `package.toml` manifest:
 *
 *   <root>/pkg/<name>/package.toml
 *   <root>/pkg/<name>/src/mod.mz        (default entry)
 *   <root>/pkg/<name>/examples/...      (optional)
 *   <root>/pkg/<name>/tests/...         (optional)
 *
 * Search order (first match wins):
 *   1. ./.mozhi/pkg/<name>/          (project-local installs)
 *   2. nx_modules/<name>/            (nxc installs: nearest ancestor of
 *                                     script/package context, then cwd)
 *   3. $MZ_LIB/pkg/<name>/           (existing MZ_LIB override)
 *   4. $MZ_LIB/<name>/               (custom nxc install destination)
 *   5. ~/.mozhi/pkg/<name>/          (global installs)
 *
 * The manifest is parsed leniently: any `key = "value"` line wins for the
 * keys name/version/entry/description regardless of section headers, so
 * manifests with typo'd or missing sections still load. When no `entry`
 * key is present the resolver probes: entry → src/mod.mz → src/<name>.mz
 * → <name>.mz → mod.mz → main.mz.
 */
#ifndef MZ_PKG_H
#define MZ_PKG_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char* name;     /* manifest name (malloc'd or NULL) */
    char* version;  /* manifest version (malloc'd or NULL) */
    char* root;     /* package root dir (malloc'd) */
    char* entry;    /* entry file path, relative to root (malloc'd) */
} MzPkgInfo;

/* Release fields of an MzPkgInfo. */
void mz_pkg_info_free(MzPkgInfo* info);

/* Resolve an installed package by import name. Returns 1 and fills *out
 * (entry path = root + "/" + entry, guaranteed to exist) when found.
 * Returns 0 when no installed package matches. Never returns a package
 * whose entry escapes its root (traversal, absolute paths and escaping
 * symlinks are rejected). Does not grant filesystem sandbox permissions. */
int mz_pkg_resolve(const char* pkg_name, MzPkgInfo* out);

/* --- import-time package context -------------------------------------
 * While an installed package's entry file is being evaluated, its root
 * is published here so that file-path imports inside the package
 * (`import helper from "src/helper.mz"`) resolve relative to the
 * package root. Callers save the previous value and restore it. */
const char* mz_pkg_current_dir(void);
void mz_pkg_set_current_dir(const char* dir);

#ifdef __cplusplus
}
#endif

#endif /* MZ_PKG_H */
