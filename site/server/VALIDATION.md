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
- Invalid API authentication, incorrect SHA256, invalid/wrong-machine ELF,
  traversal, missing releases and sanitized database/storage errors rejected.
- Local actual x86_64 shell installation, failed-checksum preservation, exact
  incorrect-version rejection, legacy/foreign-link preservation and interrupted
  activation recovery before network access.
- Existing site build/typecheck/format/static and 18 browser/accessibility tests.
- One public shell installer (`/install.sh`). No Python backend was found under
  site/; unrelated compiler/release/test Python utilities were not removed.
- No runtime/compiler source or immutable published runtime bytes changed. No
  test ELF fixture, new release or latest pointer was published by these tests.

## Actual live result — preview readiness PASSED

Netlify deploy preview: https://deploy-preview-13--cbmz.netlify.app
Verified source: `0ec6366d52feb672b362b5350ac3e058168a94b5`.
Distribution run: https://github.com/crossberry-in/mozhi/actions/runs/46604295726
All three jobs passed: native x86_64, native ARM64 and live-preview readiness.
Website run 46604295737 also passed.

Actual deployed health returned `status: "ok"`, `backend: "node"`,
`nxdb: "connected"`, SDK `nxmirror-db` version `1.1.1`,
`binary_storage: "private_startup_round_trip_verified"` and
`atomic_catalog_cas: "startup_concurrent_probe_passed"`.
This verifies real SDK authentication/schema, private 1 MiB
upload/download/SHA256/delete and a concurrent conditional-update smoke check.
The live job also checked public catalog/shell delivery and rejection of both
missing and invalid upload authorization. The public release catalog was empty.
**No release was uploaded or published, and no latest pointer was changed.**

Earlier HTTP 503 `backend_not_configured` results were resolved after environment
configuration and support for the official SDK token credential form. They are
historical failures, not the current preview result. Production deployment at
https://cbmz.netlify.app is not certified by these preview checks.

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

The historical live successes above predate this policy change. Rerun deployment
readiness after redeploying. The updated probe submits only an invalid upload
operation with no auth and expects validation HTTP 400, with no release/session
created. This is not a new live upload/publish success claim.

## Gates still required

1. Repeat the passed preview readiness checks after production deployment:
   `/api/health` must succeed through the real SDK: explicit authentication,
   SQLite connectivity/schema and private 1 MiB upload/download/SHA256/delete
   startup probe. SDK connect returning an object is not sufficient.
2. Authorized agent must upload the two already natively verified real binaries,
   review metadata and licensing, and separately authorize publish. Test fixtures
   must never be used as public releases. No automatic seeding is performed.
3. Verify live versioned/latest downloads and exact SHA256, both native installer
   targets, previous-version access, keyless rollback and published-delete
   rejection on the actual service.
4. Beyond the passed concurrent-CAS startup smoke check, verify sustained NxDB
   concurrent-write durability, storage throughput and the
   Netlify 60-second/20 MB streaming constraints. Local SQLite contract tests do
   not certify the remote service's persistence implementation.

5. Implement and test ownership-aware migration from
   `mozhi-website-installer-v1`; safe refusal alone does not meet that requirement.

Until these pass, keep the PR draft and the proven production installation flow
unchanged. Private orphan-object GC and stale upload-session cleanup are explicitly
not claimed: they require reference-safe operational cleanup, never prefix deletion.
