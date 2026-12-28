# MZLib API — Probe Results, Missing Operations, and the Backward-Compatible Extension

Status: **probed live on 2026-12-27/28** (this session, `curl` against
`https://mzlib.vercel.app`). This document exists because master prompt §9
requires: *"If the MZLib API does not support a required operation,
document the missing API and implement a backward-compatible extension
rather than assuming an endpoint exists."*

## 1. What the hosted registry serves (verified live)

Base: `https://mzlib.vercel.app` (service name "mz lib", `dataMode:
"github"` per `/api/health`). Envelope everywhere:
`{"success": bool, "data": ..., "meta": ..., "error": ...}`.

| Endpoint | Method | Verified response |
|---|---|---|
| `/api/health` | GET | `{"success":true,"data":{"service":"mz lib","dataMode":"github","counts":{"packages":43,"verified":41,"categories":11},"catalogUpdated":"...","engine":{...},"security":{...}}}` |
| `/api/search?q=<q>` | GET | `{"success":true,"data":[{package},...]}` — package objects with `name, owner, fullName, version, description, author, license, category, categorySlug, tags[], verified, sample, type, install, stars, updatedAt, verifiedAt, manifestFile, files[], binaryOnlyMZX, module, abi, platforms[]` |
| `/api/packages/<name>` | GET | exact-name lookup; hit → `{"success":true,"data":{package}}`; miss → `{"success":false,"data":null,"error":{"code":"NOT_FOUND","message":"No package named \"json\" in the index."}}` |
| `/api/packages` | POST | **not a publish endpoint** — a POST with a JSON body reaches the site's redirect handler (HTTP 308 in the probe); no accepted, documented publish contract |
| `/api/mz-http/` | GET | documented on the site; not exercised by the client |

Observed content policy: packages live in GitHub repositories (probed
entries are owned by the `mozhi-cb` org, e.g. `fullName:
"mozhi-cb/mz-json"`, `install: "mz i github:mozhi-cb/mz-json"`), consistent
with `dataMode: "github"` — the catalog indexes GitHub-hosted package
repositories rather than storing uploads.

## 2. Missing operations for the §9 publishing flow

The master prompt's publishing pipeline needs an endpoint that accepts
registry metadata for a new package/version. Probed result:

- **There is no documented publish/metadata-submission endpoint.**
  Assuming one exists would violate §9; this document is the required
  record of the gap.

Concretely missing: `POST /api/packages` (metadata submission), version
listing per package, artifact upload, and any authenticated write surface.

## 3. Backward-compatible extension implemented (no site changes)

`mz pkg publish` (tera) implements the full client-side pipeline and
degrades gracefully at the registry step instead of faking success:

1. Full verification pipeline must pass (a failed mandatory check blocks
   publishing — PKG002 "publish blocked").
2. Publish bundle written to `build/publish/`:
   - `registry-entry.json` — metadata in the **exact schema the registry
     serves** (the `/api/search` package object), so a future endpoint (or
     the existing GitHub ingestion) can ingest it without transformation;
   - `checksums-sha256.txt`, `verify-report.json`, artifact (for MZX
     packages).
3. Idempotency check against the live registry: a same name+version that
   already exists **blocks** the publish (never overwrite a released
   version); a different existing version publishes as a new release with
   a warning.
4. Optional GitHub release (`--repo owner/repo`, token via the standard
   `GITHUB_TOKEN`/`MOZHI_GH_TOKEN`/`GH_TOKEN`/`MOZHI_GITHUB_TOKEN` chain,
   `~/.mozhi/auth.json` supported): creates the tag + release
   (`prerelease: true`) and uploads the bundle assets — matching the
   registry's GitHub-based data mode.
5. Registry metadata submission attempt: the client POSTs the
   `registry-entry.json` to `{base}/api/packages` and reports the real
   HTTP status. With today's hosted registry this yields 404/308 → the
   publish is reported **"staged"** (exit code 2), never "published"
   (exit 0 requires both release + registry acceptance).
6. Publish report at `build/publish/publish-report.json` records every
   step's outcome.

When the registry grows a publish endpoint, the client's POST is already
in place and will start succeeding without a client change; the response
contract to implement server-side is: `201 {"success":true,"data":{package}}`
after validation, `409` on version conflict (client treats non-2xx as
"staged", so existing behavior stays compatible).

## 4. Client entry points (this branch)

| Function | File | Notes |
|---|---|---|
| `mz_mzlib_base()` | `interpreter/src/mz_mzlib.cpp` | `MOZHI_MZLIB_URL` override (hermetic tests) |
| `mz_mzlib_health()` | same | GET `/api/health`, tolerant envelope parse |
| `mz_mzlib_search()` | same | GET `/api/search?q=` (used by `mz search`) |
| `mz_mzlib_package()` / `mz_mzlib_name_available()` | same | exact-name lookup + idempotency helper |
| `mz_mzlib_publish()` | same | POST `/api/packages` (documented missing API) |
| `mz_fetch_request()` | `interpreter/src/mz_fetch.cpp` | new POST/PUT transport; Authorization header stays GitHub-hosts-only, token never in argv/output |

Tests: `tests/pkg_publish_test.py` runs the whole surface against a local
mock registry reproducing the probed envelope/schema (52 checks).

## 5. What would make publishing fully automatic

1. A publish endpoint on mzlib (or a documented GitHub ingestion path —
   e.g. the catalog reading `registry-entry.json` from a release asset or
   a well-known repo file). Client-side support already exists for both.
2. Registry-side verification status (`verified: true`) remains the
   registry's decision; the client never self-declares verified.
