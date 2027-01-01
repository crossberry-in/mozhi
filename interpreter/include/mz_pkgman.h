/*
 * mz_pkgman.h — package manager CLI (mz install / pkg / cache / list / info).
 *
 * Implements the 3.14.0 package-manager spec's command surface for the
 * interpreter CLI:
 *
 *   mz install <source>...        [-g] [--force] [--root DIR]   (alias: mz i)
 *   mz pkg add <name|publisher/name[@ver]>  registry-aware install
 *   mz registry show|status|refresh|verify  dynamic registry config
 *   mz uninstall <name>...
 *   mz update <name> | --all
 *   mz list [--available]
 *   mz search <query>
 *   mz info [name]
 *   mz pkg create|build|verify|inspect|info|list|clean ...
 *   mz cache info|clean
 *
 * Install scopes (mz install / mz i):
 *   default          <cwd>/.pkg/<name>/   + registry <cwd>/pkg.json
 *   -g | --global    $MOZHI_PACKAGES or ~/.mozhi/packages/<name>/
 *                    + registry ~/.mozhi/pkg.json (legacy installed.toml
 *                    mirrored)
 *
 * pkg.json is written automatically on every install/uninstall/update and
 * registers name, version, source, ref, commit and install time; 'mz pkg
 * info' and 'mz pkg list' read it.
 *
 * Storage layout (spec §6, honoring MOZHI_PACKAGES and MOZHI_HOME overrides):
 *   <cwd>/.pkg/<name>/                             local installs (default)
 *   $MOZHI_PACKAGES or ~/.mozhi/packages/<name>/   global installs (-g)
 *   ~/.mozhi/cache/git/                            Git clone cache
 *   ~/.mozhi/registry/registry.json                cached registry index
 *   ./pkg.json | ~/.mozhi/pkg.json                 install registries
 *   ~/.mozhi/installed.toml                        legacy global record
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
int cmd_pkg_add(int argc, char** argv);    /* mz pkg add <name|publisher/name> */
int cmd_registry(int argc, char** argv);   /* mz registry <show|status|refresh|verify> */
int cmd_cache(int argc, char** argv);      /* mz cache info|clean */

#ifdef __cplusplus
}
#endif
#endif /* MZ_PKGMAN_H */
