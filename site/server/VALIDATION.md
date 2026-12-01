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

Native run 46594533307 passed both targets. Run 46594961888 again passed both
native targets, but its separate live-readiness job failed as described below.
Subsequent source updates add stronger interrupted-shell recovery tests.

## Actual live result — BLOCKED

Netlify deploy preview: https://deploy-preview-13--cbmz.netlify.app
Live readiness run: 46594961888, job/check 142462036630.
Actual reported result: **HTTP 503 `backend_not_configured`**.

At least one required variable is not available to the deployed Function. Values
configured only in the Production context or Build scope will not necessarily be
visible in Deploy Preview Functions. Set the three variables in Netlify's private
environment settings with Functions scope and the appropriate preview context,
then redeploy. Never paste values into chat, logs, issue bodies or this file.

Required: NXMIRROR_APP_DB_ID, NXMIRROR_APP_DB_PASSWORD, independent
NXMIRROR_API_KEY (at least 32 characters). NODE_ENV=production and
MAX_UPLOAD_SIZE=16777216 are the documented deployment settings.

## Gates still required

1. `/api/health` must succeed through the real SDK: explicit authentication,
   SQLite connectivity/schema and private 1 MiB upload/download/SHA256/delete
   startup probe. SDK connect returning an object is not sufficient.
2. Authorized agent must upload the two already natively verified real binaries,
   review metadata and licensing, and separately authorize publish. Test fixtures
   must never be used as public releases. No automatic seeding is performed.
3. Verify live versioned/latest downloads and exact SHA256, both native installer
   targets, previous-version access, authenticated rollback and published-delete
   rejection on the actual service.
4. Verify actual NxDB concurrent-write/CAS durability, storage throughput and the
   Netlify 60-second/20 MB streaming constraints. Local SQLite contract tests do
   not certify the remote service's persistence implementation.

Until these pass, keep the PR draft and the proven production installation flow
unchanged. Private orphan-object GC and stale upload-session cleanup are explicitly
not claimed: they require reference-safe operational cleanup, never prefix deletion.
