/*
 * mz_pkgman.h — package manager CLI (mz install / pkg / cache / list / info).
 *
 * Implements the 3.14.0 package-manager spec's command surface for the
 * interpreter CLI:
 *
 *   mz install <source>...        [--force] [--root DIR]
 *   mz uninstall <name>...
 *   mz update <name> | --all
 *   mz list [--available]
 *   mz search <query>
 *   mz info <name>
 *   mz pkg create|build|verify|inspect|list|clean ...
 *   mz cache info|clean
 *
 * Storage layout (spec §6, honoring MOZHI_PACKAGES and MOZHI_HOME overrides):
 *   $MOZHI_PACKAGES or ~/.mozhi/packages/<name>/   installed packages
 *   ~/.mozhi/cache/git/                            Git clone cache
 *   ~/.mozhi/registry/registry.json                cached registry index
 *   ~/.mozhi/installed.toml                        install record
 *
 * Security: package source code, shell scripts, install hooks and
 * manifest-supplied commands are NEVER executed. Git is invoked through
 * execvp with validated arguments (no shell), remote URLs are restricted
 * to https, installed trees are copied rejecting symlinks that escape the
 * package, and installs are atomic (staging dir + rename).
 */
#ifndef MZ_PKGMAN_H
#define MZ_PKGMAN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Mirror the global CLI flags (--json/--color/--verbose) into the package
 * manager's diagnostics; main calls this after parse_global_flags. */
void mz_pkgman_set_output_mode(int json_mode, int color_mode, int verbose);

int cmd_install(int argc, char** argv);    /* mz install <source>... */
int cmd_uninstall(int argc, char** argv);  /* mz uninstall <name>... */
int cmd_pkg_update(int argc, char** argv); /* mz update <name>|--all */
int cmd_pkg_list(int argc, char** argv);   /* mz list [--available] */
int cmd_pkg_search(int argc, char** argv); /* mz search <query> */
int cmd_pkg_info(int argc, char** argv);   /* mz info <name> */
int cmd_pkg(int argc, char** argv);        /* mz pkg <subcommand> ... */
int cmd_cache(int argc, char** argv);      /* mz cache info|clean */

#ifdef __cplusplus
}
#endif
#endif /* MZ_PKGMAN_H */
