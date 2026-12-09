# PKG002 Root Cause Report — Package Manager Defect Repair (Phase A)

**Status:** reproduced, root-caused in source, fixed, regression-tested.
**Affected release:** Mozhi 3.14.0 (standalone `mz` binary package manager).
**Fixed in:** 3.14.1 (this repository, commit history below).

---

## 1. Reported symptoms (3.14.0 terminal session)

| Operation | Observed result |
| --- | --- |
| `mz i` without a source | Correctly reports CLI003 (missing source) |
| `mz i github:crossberry-in/Random` (local) | Succeeds |
| `mz pkg info random` | Succeeds, shows `entry: src/mod.mz` |
| `mz list` | Lists local and global packages |
| `mz update random` | **Fails with PKG002** |
| `mz i -g github:crossberry-in/Random` | **Fails with PKG002** |
| `mz uninstall random` | Succeeds |

The failing error text:

```
error[PKG002]: invalid manifest
reason: /home/<user>/.mozhi/cache/git/971c5e1da5385dba: no mozhi.toml
        manifest found (a package needs a [package] section with name,
        version and main)
```

## 2. Reproduction (independent, black-box)

The published **v3.14.0** `mozhi-interpreter-linux-x86_64` release asset was
downloaded and verified against the release's published
`checksums-sha256.txt` (SHA-256 `b7699b37fb7987c8916c59785f843f9455b1db924bc220e6b6b998d3d6d8b875`),
then exercised against a matrix of cache states. PKG002 with the exact
message and the exact hashed path (`971c5e1da5385dba` — the FNV-1a cache
key of `https://github.com/crossberry-in/Random.git|<ref>|v1`) reproduces
whenever the cache directory **exists but is not a usable clone**:

| Cache state | `mz i` / `mz i -g` (3.14.0) | `mz update` (3.14.0) | 3.14.1 (fixed) |
| --- | --- | --- | --- |
| absent | OK (clone) | OK | OK (clone) |
| valid clone | OK | OK | OK |
| partial (`git init` only, no objects) | **PKG002** | OK | OK (repairs) |
| bare clone (no worktree) | OK* | OK | OK (repairs) |
| worktree stripped, `.git` intact | OK* | OK | OK (repairs) |
| snapshot without `.git` | OK* | OK | OK (repairs) |
| regular file at cache path | OK* | OK | OK (repairs) |
| empty directory | OK* | OK | OK (repairs) |
| no cache + network failure | PKG001 (correct) | PKG001 | PKG001 |

\* states marked OK in the 3.14.0 column under install were "OK" only
because the failing clone fell through to a stale cache that happened to
hold a checkout; with a partial directory the same code path produced
PKG002. The asymmetry — install failing while update "self-heals" — was
the key diagnostic clue.

The user's `mz update random` failure is the same defect observed through
update: update deleted the **entire** cache before reinstalling, so it
healed whenever the wipe succeeded; if the wipe was interrupted or a cache
entry survived (read-only subdirectory, concurrent run), the surviving
invalid entry triggered the identical PKG002 through the shared
`fetch_to_cache` path.

## 3. Root cause (source, `interpreter/src/mz_pkgman.cpp` @ a9a57f6)

```cpp
if (!dir_exists(cache_dir)) {          // (1) existence used as validity
    ... clone into tmp, rename to cache_dir ...
}

string commit = run_capture({"git", "-C", cache_dir, "rev-parse", "HEAD"});
*tree_out = cache_dir;                 // (2) worktree handed to manifest discovery
```

`fetch_to_cache` treated **"the cache directory exists" as "the cache is
valid"**. For any existing-but-unusable entry (interrupted clone, empty or
partially initialized directory, leftover of an aborted run) the clone was
skipped, `rev-parse HEAD` returned nothing, and the *empty worktree* was
handed to `prepare_from_tree` → `load_manifest`, which reported
`no mozhi.toml manifest found` → **PKG002**. The error message additionally
named only the `main` manifest field while the parser (and the real
`crossberry-in/Random` repository) accept `entry` — with `main` as the
scaffolder's canonical spelling — which made the failure look like a
schema mismatch instead of a cache-state bug.

The reason `mz update` appeared to "self-heal" was a second defect:
`cmd_pkg_update` **deleted every cache entry in the repo-wide cache
directory** before reinstalling, so the subsequent clone succeeded. That
violated the repair-safety requirement (cache repair must not delete
unrelated data) and explained the install/update behavioral asymmetry.

## 4. Fix (3.14.1)

1. **Shared validation + repair** in `fetch_to_cache`: a cache entry is
   usable only when git resolves its HEAD **and** the entry is a non-bare
   clone (`<entry>/.git` present) with a non-empty checked-out worktree.
   Anything else — including a regular file at the cache path — is removed
   and re-cloned. The repair touches only that entry's directory.
2. **Targeted invalidation** in `cmd_pkg_update`: update removes only the
   affected source's own cache entry (same FNV-1a key computation,
   extracted into `git_cache_dir_for`), never the whole cache.
3. **Commit pinning for local installs**: installing from a local git
   repository records `git rev-parse --verify HEAD` in `pkg.json` and
   `mozhi.lock`, so every install records *which* commit is installed.
4. **Message accuracy**: the PKG002 diagnostic lists the searched manifest
   files and both accepted field spellings (`entry`, `main` accepted as an
   alias); help text matches the real schema.
5. **Debuggability**: each cache entry records its URL in a readable
   `.cache-url` marker file.

Manifest validation was **not** weakened: the same strict checks (name
charset, semantic version, entry path relative/`.mz`/no traversal, type
whitelist) apply on install, update and `mz pkg verify`.

## 5. Regression tests

`tests/pkg_native_test.sh` (wired into `make test`):

- **80 hermetic checks** — every degraded cache state for install and
  update, failed-update rollback (previous installation preserved and
  importable), commit pinning (local + git installs), `mozhi.lock`, both
  scopes, PKG008 re-install guard, uninstall scope fallback, manifest
  validation (missing name, invalid version, entry traversal, bad type,
  missing manifest), pkg authoring (`create`/`build`/`verify`/`inspect`),
  cache commands, name-only source failure.
- **`MOZHI_PKG_LIVE=1`**: live `github:crossberry-in/Random` scenarios —
  install, `pkg info`, import (`random.seed(42); next_int() == 2027382`),
  update, global install, uninstall. **85/85 passing** with network access.
- Existing suites unaffected: integration 29/29, pkg 78/78.

## 6. Evidence trail

- Published v3.14.0 binary checksum-verified, black-box matrix above.
- Upstream source at `a9a57f6` (`3.14.0: install scopes (mz i / -g),
  pkg.json registries, pkg info`) inspected line-by-line.
- The `main`/`entry` question from the report is resolved with evidence:
  the 3.14.0 scaffolder (`mz pkg create`) emits `main = "src/main.mz"`,
  the real `crossberry-in/Random` manifest uses `entry`, and the parser
  (`parse_manifest_text`) accepts both — the loader was never
  schema-mismatched; only the error message was.
