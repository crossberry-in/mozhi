# MZLib Dynamic Registry Integration — Implementation Report

Status: **implemented and verified on the `feat/mzlib-registry-integration`
branch** (Mozhi CLI, native toolchain). This document records what was
inspected, reused, added, changed and verified for the dynamic registry
configuration and publisher-qualified package resolution (`mz pkg add`,
`mz registry`). It follows the inspect-first / plan-second / implement-
third discipline; the API surface was probed live before any client work.

## 1. Architecture review summary (stage 1)

- The user-facing `mz` CLI ships in two distributions: the npm launcher
  (`npm/lib/cli.js` + helpers, `mz install|search|pkg ...`) and the native
  C++ interpreter CLI (`interpreter/src/mz_pkgman.cpp`, ~6k lines: install
  pipeline with platform/ABI gating (PKG013), SHA-256 verification
  (PKG016), conflict/cycle detection (PKG015/PKG006), atomic staging +
  rollback, `pkg.json`/`mozhi.lock` records, publish pipeline).
- The existing MZLib registry client (`interpreter/src/mz_mzlib.cpp` +
  `interpreter/include/mz_mzlib.h`) already documented the live API
  (see `MZLIB_API_NOTES.md`, probed 2026-12): `/api/health`,
  `/api/search?q=`, `/api/packages/<name>`, POST `/api/packages`
  (documented missing publish API).
- The existing multi-registry manager (`mz i rg`), the npm registry
  client (`npm/lib/registry.js`) and the static `mozhi-registry.json`
  are separate, untouched mechanisms.

## 2. Registry API re-verification (stage 2, 2027-01-01)

Probed live against `https://mzlib.vercel.app` (no invented endpoints):

- `GET /api/health` → `{"success":true,"data":{"service":"mz lib",
  "dataMode":"github","counts":{...}}}` (43 packages / 41 verified).
- `GET /api/search?q=<q>` → `{"success":true,"data":[{package},...]}`;
  record schema confirmed: `name, owner, fullName, version, description,
  author, license, category, categorySlug, tags[], verified, sample,
  type, install, stars, updatedAt, verifiedAt, manifestFile, files[],
  binaryOnlyMZX, module, abi, platforms[]`.
- `GET /api/packages/<name>` → hit: `{"success":true,"data":{package}}`;
  miss: `{"success":false,"data":null,"error":{"code":"NOT_FOUND",...}}`.
- Publisher field: `owner` (`crossberry-in`, `mozhi-cb`, ...); platforms
  use `linux-aarch64` / `linux-x86_64`; `abi` is 0 for source records and
  the MZX ABI version for binary records; `install` strings use
  `mz i github:<owner>/<repo>[#ref]`.
- The registry configuration document now exists in `mz-docs` (`registry.json`,
  commit `5975fea`): `{"schema_version":1,"registry":{"name":"MZLib",
  "package_url":"https://mzlib.vercel.app","enabled":true}}`.

## 3. What was reused (untouched behavior)

- `mz_fetch_*` transport + TTL cache (`mz_fetch.cpp/h`) — config fetch,
  manifest fetch, release artifacts, checksum sidecars; stale-cache
  offline behavior inherited.
- `install_one` / `install_binary_release` / `install_binary_from_manifest`
  — the entire install pipeline (manifest-first binary-only releases,
  platform artifact selection, SHA-256 sidecar verification, atomic
  staging, `pkg.json` records). `mz pkg add` constructs the verified
  identity and delegates; no install logic was duplicated.
- `mz_mzlib_search`/`mz_mzlib_package`/`mz_mzlib_health` clients and the
  `MzMzlibPackage` record.
- `pkg_diag` diagnostics, `mz_ttyui` output helpers, `valid_pkg_name`,
  install scopes (`-g`, `--root`), the npm launcher surface and all
  existing registries (`mz i rg`, NxMirror, mozhi-doc registry).

## 4. New files

| File | Purpose |
| --- | --- |
| `interpreter/include/mz_regcfg.h` + `interpreter/src/mz_regcfg.cpp` | Dynamic registry configuration: bootstrap fetch from `raw.githubusercontent.com/crossberry-in/mz-docs/main/registry.json`, schema v1 validation (https, trusted public host, enabled, optional `default_publisher`), last-known-good cache (`$MOZHI_HOME/cache/registry-config-validated.json`, never overwritten by invalid documents), offline fallback, `MOZHI_MZLIB_URL` / `MOZHI_REGISTRY_CONFIG_URL` overrides. |
| `tests/pkg_registry_test.sh` | 70-check hermetic suite (groups A–D below). |

## 5. Modified files

| File | Change |
| --- | --- |
| `interpreter/src/mz_mzlib.cpp` | `mz_mzlib_base()` now resolves through `mz_regcfg_base_url()` (override → validated config → last-known-good cache → built-in default); envelope parser fixed to match brackets across nested arrays (`"files":[]` previously terminated a multi-record search after the first record). |
| `interpreter/src/mz_pkgman.cpp` | `cmd_pkg_add` (official-first + alternatives + explicit identity), `cmd_registry` (`show|status|refresh|verify`), search filters (`--all/--official/--publisher`) with publisher-labeled rows and official-first ordering, `mz pkg` dispatch + usage. |
| `interpreter/include/mz_pkgman.h` | `cmd_pkg_add` / `cmd_registry` declarations, header doc. |
| `interpreter/src/main.cpp` | `mz registry` dispatch + help lines. |
| `tests/pkg_mock_server.py` | Additive fixture-driven MZLib routes: `/api/health`, `/api/search`, `/api/packages/<name>`, `/registry-config.json`. Existing routes unchanged. |
| `tests/pkg_fast_test.sh` | Pre-existing fixture bug fixed: `raw/linker/lib/main` directory was never created (cp failed, fixture silently missing). |
| `mz-docs`: `registry.json`, `content/mz-registry.md`, `content/package-manager.md` | `default_publisher` field added (additive); new `MZ registry` documentation page (implemented behavior only); pointer section in the package manager page. |

## 6. Resolution semantics (implemented)

- Bare `mz pkg add datetime`: registry search → exact-name records →
  official publisher (`crossberry-in`, from config) verified record wins →
  identity trail printed → existing install pipeline.
- Official missing: alternatives report (numbered verified publishers,
  platforms, description), exit code **3**, nothing installed, explicit
  `mz pkg add publisher/name` hint. Unverified publishers are excluded.
- Explicit `publisher/name`: exact identity only — a miss reports
  `Package not found: <publisher>/<name>` (PKG017) and never falls back
  or lists alternatives.
- Preflight gates before any download: verified (`PKG018`,
  `--allow-unverified` override), identity owner match (`PKG017`),
  version pin match (`PKG019`), platform coverage (`PKG013`), ABI
  compatibility (`PKG020`).
- Errors: `REG001` (config invalid), `REG002` (disabled), `REG003`
  (unreachable) — fail-closed, never a silent success.

## 7. Verification results

| Suite | Result |
| --- | --- |
| `tests/pkg_registry_test.sh` (new, hermetic, mock registry + mock GitHub) | **70 passed, 0 failed** — A: config valid/invalid JSON/missing package_url/http scheme/private+reserved hosts/schema v2/disabled/refresh/offline last-known-good/verify checklist; B: official-first install, alternatives discovery (exit 3, nothing installed), explicit installs, explicit misses, owner mismatch, unverified blocked + override, version pins, malformed specs; C: poisoned checksum (PKG016), platform rejection (PKG013), unreachable registry (REG003); D: backward compatibility (bare search, direct `mz i github:`, `pkg list/info`, local-path routing). |
| `tests/pkg_fast_test.sh` (existing) | **58 passed, 0 failed** (after the pre-existing fixture mkdir fix). |
| `tests/pkg_publish_test.py` (existing) | **52 passed, 0 failed**. |
| `tests/pkg_test.sh` (existing, npm launcher) | **78 passed, 0 failed**. |
| Live smoke | `mz registry status` against the real `mzlib.vercel.app` + real `mz-docs` config: validated config, health ok; `mz search geom --official`; not-found text for the live `datetime` sample record (unverified, anonymous → "No verified packages were found."). |

Platforms: all suites derive the runtime platform id at runtime
(`mzx_platform_id()`), so the platform/ABI assertions hold on any host;
the CI matrix runs linux-x86_64 and linux-arm64 builds of the same
interpreter sources (no architecture-specific code was added).

## 8. Security verification

- https enforced; scheme/host trust policy rejects http, IP literals,
  private/loopback ranges, reserved suffixes, userinfo, query/fragment,
  non-443 ports (tests A5/A6).
- Invalid or unsupported configuration documents never poison the
  last-known-good cache (A3/A4/A7); the cache keeps the machine working
  offline (A10).
- Alternative suggestions never bypass verification: unverified records
  are filtered from the alternatives list (B2) and blocked for explicit
  installs (B7).
- Identity spoofing: explicit publisher installs match the record owner
  exactly (B5b); bare installs match the configured official publisher.
- Integrity: release artifacts are SHA-256 verified against sidecars by
  the existing pipeline; poisoned sidecars fail closed (C1).
- No credentials in the registry configuration or in any new cache file;
  tokens are never sent to the registry (unchanged `mz_fetch` rule).

## 9. Remaining limitations

- The registry serves latest-version metadata only (`PKG019` explains
  release-tag installs for older versions).
- The publish endpoint remains the documented missing API
  (`MZLIB_API_NOTES.md` §2) — unchanged.
- The alternatives report shows the first 20 search hits; the registry
  caps search results.
- npm-launcher `mz pkg add` keeps its alias-to-install behavior; the
  publisher-qualified flow is native-CLI first (matching where the
  package pipeline lives).

## 10. Landing and CI repairs

Merged through pull requests (merge commits, no force pushes):

| Step | Commit | PR |
| --- | --- | --- |
| dynamic registry config + client wiring | `65c572f` | #24 |
| publisher-qualified resolution + registry commands | `f12be45` | #24 |
| hermetic suite + mock routes + fixture fix + report | `f875cbd` | #24 |
| release tag | `v3.20.0-mzregistry1` at `ea388b2` | release 506568749 |

Follow-up CI repairs (test-only, both failures pre-existing on the
3.20.0 baseline and masked by suite ordering):

- `Interpreter Tests` aborted at `cpp_migration_test` (counter asserted
  37 owned interpreter `.cpp` units while the tree holds 39). Repaired in
  PR #25 (`fbb491d`): the counter now pins the real count (31 `src/` +
  8 `modules/`).
- With the abort gone, a second pre-existing failure surfaced:
  `pkg_native_test.sh` still expected the pre-tera missing-manifest
  message. Repaired in PR #26 (`66273f2`). After both repairs the
  `Interpreter Tests` workflow is **green on main** (run on `66273f2`).
- `Runtime correctness and benchmark smoke` fails identically on the
  v3.20.0-tera2 baseline (2026-12-27 onward, same four jobs:
  linux-integration ×2, polyglot-benchmark ×2) and on this branch; it is
  a pre-existing benchmark-workflow failure outside this integration's
  scope and was not touched.
