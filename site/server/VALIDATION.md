# Distribution platform validation and deployment gate

## Implemented, not a claim of complete live deployment

Draft PR: https://github.com/crossberry-in/mozhi/pull/13

Official package: `nxmirror-db@1.1.1`, registry tarball SHA512 verified, README,
TypeScript declarations and actual ESM implementation inspected. SDK calls used:
`connect`, `connectInfo`, `query`, `exec`, `storage.upload`, `storage.download`,
`storage.delete`. See README.md for exact endpoints and request protocols.

## Passed

- Node SDK and shell native x86_64 + ARM64 jobs, including the real unchanged
  SHA256-pinned runtime archives, not an emulator or cross-build-only claim.
- Real installed SDK against an explicitly labeled HTTP contract fixture backed
  by real SQLite: authentication-header serialization, SQL/CAS catalog writes,
  private object upload/download/delete, 16 MiB upload/streaming download,
  checksum/ELF validation, manual publish, concurrent publication conflict,
  immutable published files, previous-version access and rollback.
- Incorrect SHA256, invalid/wrong-machine ELF,
  traversal, missing releases and sanitized database/storage errors rejected.
- Local actual x86_64 shell installation, failed-checksum preservation, exact
  incorrect-version rejection, legacy/foreign-link preservation and interrupted
  activation recovery before network access.
- Existing site build/typecheck/format/static and 18 browser/accessibility tests.
- One public shell installer (`/install.sh`). No Python backend was found under
  site/; unrelated compiler/release/test Python utilities were not removed.
- No runtime/compiler source or immutable published runtime bytes changed. No
  test ELF fixture was published by the local/contract tests. The separate
  owner-approved real 3.12.0 publication is recorded below.

## Actual live result — preview readiness PASSED

Netlify deploy preview: https://deploy-preview-13--cbmozhi.netlify.app
Verified source: `0ec6366d52feb672b362b5350ac3e058168a94b5`.
Distribution run: https://github.com/crossberry-in/mozhi/actions/runs/46604295726
All three jobs passed: native x86_64, native ARM64 and live-preview readiness.
Website run 46604295737 also passed.

Actual deployed health returned `status: "ok"`, `backend: "node"`,
`nxdb: "connected"`, SDK `nxmirror-db` version `1.1.1`,
`binary_storage: "private_startup_round_trip_verified"` and
`atomic_catalog_cas: "startup_cas_guard_probe_passed"`.
This verifies real SDK authentication/schema, private 1 MiB
upload/download/SHA256/delete and a sequential conditional-update (CAS guard)
smoke check. The guarded-update contract is probed strictly sequentially
because the cloud provider serves truly concurrent statements from snapshots
(observed: both guarded UPDATEs report changes=1 while the row advances once);
snapshot races on catalog writes are instead caught by post-write
verification inside the mutation path.
The live job also checked public catalog/shell delivery and rejection of both
missing and invalid upload authorization. The public release catalog was empty.
**At that historical readiness stage, no release was uploaded or published.**

Earlier HTTP 503 `backend_not_configured` results were resolved after environment
configuration and support for the official SDK token credential form. They are
historical failures, not the current preview result. Production deployment at
https://cbmozhi.netlify.app is not certified by these preview checks.

## Current access policy — keyless by explicit owner request

The owner explicitly requested no API key, including for upload. Current server
and client code no longer read an upload/publish key or require Authorization.
Upload, draft review, publish, rollback and draft deletion are all anonymous.
Anyone who reaches the deployment can mutate the release catalog within the
remaining validation/rate/immutability limits. Checksums and ELF validation do
not authenticate the publisher; official release trust is therefore not assured.

NxDB SDK authentication is unchanged: configure database ID/password or
`NXDB_ID`/`NXDB_TOKEN` privately in Netlify Functions. `NODE_ENV=production` and
`MAX_UPLOAD_SIZE=16777216` remain documented settings. No database secret is
exposed to clients. All upload-key environment settings are now unused.

## Owner-approved 3.12.0 live publication — PASSED

The owner subsequently authorized workflow upload, publication and version tests.
Run: https://github.com/crossberry-in/mozhi/actions/runs/46610422710
Verified code: `bcee4e0`.

All five executed jobs succeeded: native SDK/shell/frontend checks for x86_64 and
ARM64, publication/download review, and separate live native-download jobs on
both actual CPUs. The PR-only readiness job is intentionally skipped on dispatch;
the publication job itself runs the live readiness probe.

The real NxDB catalog now has **published experimental 3.12.0**, selected as latest.
The recorded provider publication timestamp is `2026-12-01T08:47:44.575Z`.
This is not labeled stable. No prior published version was overwritten.

| Raw binary | Bytes | SHA256 |
| --- | ---: | --- |
| linux-x86_64.bin | 890464 | `85bc29f57ef16c909cb52a8be1ba4129a583ef8c97e378bed3f18c41b0ec55cc` |
| linux-aarch64.bin | 925832 | `247e27ddeb2f390e09590498b4a5461911c4da1d67261d029d84b5110f3b3a3c` |

Archive hashes, manifest entries, full bundled license notices, ELF machines,
metadata/channel and draft contents were checked before publishing. Downloads
from both `/3.12.0/<arch>.bin` and `/latest/<arch>.bin` matched exact raw byte
sizes and SHA256. Each native runner verified SHA256 before executing downloaded
bytes, then checked exact version 3.12.0 and a real `run` startup smoke program.
These are real provider downloads, not the local SDK fixture or emulation.

Earlier failed runs stopped on incomplete draft metadata, a readiness failure,
and then absent streamed Content-Length. Publication actually occurred during
run 46609981386; that run failed its post-publication header assertion, not the
publication itself. Run 46610422710 re-reviewed the immutable published release
without republishing and passed all exact-byte/hash/native download checks.
Netlify omitted Content-Length on the streamed GET: the service sets it, but
verification now checks the actual body length and SHA256 and validates the
header when present. **Strict end-to-end Content-Length delivery remains unmet.**

The functional endpoint tested is the PR13 preview, not a production API rollout:
https://deploy-preview-13--cbmozhi.netlify.app/api/releases/latest
Production frontend/API deployment is still separate, even if environments share
a database. No full live previous-version/rollback lifecycle was manufactured by
publishing another version. Do not claim that gate from this single release.

## Gates still required

1. Repeat the passed preview readiness checks after production deployment:
   `/api/health` must succeed through the real SDK: explicit authentication,
   SQLite connectivity/schema and private 1 MiB upload/download/SHA256/delete
   startup probe. SDK connect returning an object is not sufficient.
2. Verify actual production routing/environment and repeat the real download
   checks there; the successful preview publication does not certify production.
3. Verify the shell entrypoint end-to-end against the deployed service, retained
   previous-version access, rollback and published-delete rejection. Local native
   shell tests and live native raw-binary smoke tests are distinct evidence.
4. Beyond the passed CAS-guard startup smoke check, verify sustained NxDB
   concurrent-write durability, storage throughput and the
   Netlify 60-second/20 MB streaming constraints. Local SQLite contract tests do
   not certify the remote service's persistence implementation.

5. Implement and test ownership-aware migration from
   `mozhi-website-installer-v1`; safe refusal alone does not meet that requirement.

Until these pass, keep the PR draft and the proven production installation flow
unchanged. Private orphan-object GC and stale upload-session cleanup are explicitly
not claimed: they require reference-safe operational cleanup, never prefix deletion.
