# Mozhi distribution service — server-only Node.js

## Verified SDK contract

Pinned dependency: **nxmirror-db 1.1.1**, the official CrossberryWeb package from
npm, tarball SHA512 integrity checked before source inspection. Its published
README, TypeScript declarations and implementation document:

- `NxDB.connect({databaseId, password, timeoutMs, retries})`
- `db.connectInfo()` (must check `connected` and `database.engine === "sqlite"`)
- `db.query(sql, params)` / `db.exec(sql)`
- `db.storage.upload({path,file,mime,public:false})`
- `db.storage.download(fileId)` (buffers a single object, **not** a stream)
- `db.storage.delete(fileId)`

SDK endpoints inspected: POST `/api/db/connect`, POST `/api/db/query`, POST
`/api/db/storage/upload`, GET `/api/db/storage/download/:id?db=:databaseId`.
The SDK also documents resumable upload init/part/complete above 3.4 MB, up to
50 MB; this service deliberately uses private <=1 MiB SDK objects so a single
16 MiB client request is never sent through Netlify Functions. No fake SDK or
invented storage API is used. `connect()` itself suppresses probe failures, so
successful construction alone is **not** considered authenticated connectivity.

## Environment (Netlify Functions scope, never NEXT_PUBLIC)

Set privately using Netlify's environment settings:

```
NXMIRROR_APP_DB_ID=<dedicated SQLite NxDB database>
NXMIRROR_APP_DB_PASSWORD=<database password>
NODE_ENV=production
MAX_UPLOAD_SIZE=16777216
```

The official SDK token form `NXDB_ID` + `NXDB_TOKEN` can replace the database
ID/password pair. If both forms are present, the explicit password form takes
precedence. Database tokens need SQL, schema and files permissions. Database
credentials remain server-side and are never needed by release clients.
Conflicting configured database-ID aliases fail closed. Diagnostics include only
configuration source roles/context, never the ID/password/token values.

## Keyless API access — explicit owner-requested policy

The legacy release endpoints, **including upload, draft inspection, publish,
rollback and draft deletion**, remain accessible without an API key or
Authorization header. The new `/api/apt/*` administration endpoints are an
explicit exception: the APT request requires authenticated administration.
See **APT.md** for isolated credentials, signing custody and deployment gates.
Neither `mz_API_KEY` nor the former upload-key setting is read. No client-side
secret or default key is embedded. This does not remove NxDB SDK authentication.

**Security consequence:** anyone who can reach the deployment can upload valid
ELF files, publish a release, change latest by rollback or delete drafts. SHA256,
ELF checks and rate limits do not establish publisher identity or trust. Published
versions remain immutable, but unauthenticated callers can still publish new
versions and consume storage/catalog capacity. This policy is not recommended for
a trusted official binary channel; it is implemented at the owner's explicit
request. A production deployment exposes these operations to the public internet.

## Deployment

`netlify.toml` keeps the static Next.js export and adds one Node.js Netlify
Function. It uses web Request/Response streams, not a persistent server or local
disk. Netlify's documented buffered request limit is 6 MB (~4.5 MB binary), and
streamed responses are limited to 20 MB/60 seconds. Therefore uploads use <=1 MiB
parts and public downloads stream verified parts, capped at 16 MiB and a 45-second
application deadline. SDK download still buffers **one part**. Slow remote storage
can terminate a stream; clients must verify the final file checksum and retry.
Public downloads do not reveal storage URLs, object IDs, database IDs or keys.
The service sets Content-Length, but observed Netlify streamed GET responses omit
it. Clients must require the metadata's exact actual byte count and SHA256; the
publication verifier checks a Content-Length header when present. Strict
end-to-end length-header delivery is not currently certified.

Cold initialization validates configuration, authenticates explicitly and creates
namespaced tables. Critical readiness uses a durable UUID-only v2 intent, a
private random 1 MiB storage round trip, and eight unique-owner concurrent
conditional SQL updates. Exactly one `RETURNING` winner and the exact persisted
owner/revision are required; provider `changes` counts are diagnostic only.
Cleanup must verify both storage deletion and the absence of the temporary SQL
row before success. Unknown/late mutations quarantine readiness. Scoped stale
intent recovery never deletes release objects or by prefix.

Health forces a fresh proof, coalescing overlapping checks in one instance.
Writes require a successful proof within 30 seconds; backend failure invalidates
the lease. Published read-only metadata/downloads remain available with verified
connectivity even during an atomic-readiness outage. CAS, integrity or cleanup
failure still makes health/writes fail closed. A successful health response has
`X-Mozhi-CAS-Proof: returning-owner-v2`; `X-Request-ID` correlates diagnostics.

The SDK remains official `nxmirror-db@1.1.1` with retries disabled. Application
operation/body deadlines and bounded exponential retries apply only to safe
reads/deletes, never ambiguous upload/CAS replays. Catalog conflicts retry at
most eight times with backoff within a 25-second mutation deadline. Catalog CAS
uses `UPDATE ... WHERE revision=? RETURNING revision,data` and validates the
exact committed JSON/revision. Full root-cause limits, budgets, namespace,
cleanup/recovery design and regression evidence are in **CAS-VALIDATION.md**.

Limits: 100 catalog releases, 512 KiB catalog, 8 KiB release notes, 32 KiB legal
notices, one-hour upload sessions, 120 mutation requests/minute/IP (SQL
counter), 240 total requests/minute/IP/domain at Netlify. Catalog exhaustion
fails closed rather than removing previous releases. There is no publisher
identity or authorization check. Logs include only fixed
action/status codes and request IDs, not provider errors, bodies or credentials.

## API

Public: `GET /api/health`, `/api/releases`, `/api/releases/latest`,
`/api/releases/:version`, `/:version/metadata.json`, `/latest.json`,
`/:version/:architecture.tar.gz`, `/latest/:architecture.tar.gz`.
Legacy `.bin` URLs remain read-compatible for already published raw releases;
new official client uploads and installer downloads use tar.gz exclusively.
Only published releases appear in the default catalog. Draft metadata is also
publicly readable using `?draft=1`. Missing versions/latest return 404.
Published downloads use immutable caching; latest metadata/downloads use no-store.
HEAD is supported for archive/legacy download URLs; Range is explicitly rejected with 416.

All mutation endpoints below accept requests **without authentication**:

1. `POST /api/releases/upload` JSON:
   `{operation:"begin_archive",version,architecture,size,sha256,release_notes,
   license_notices,channel:"stable"|"experimental",smoke_mode:"run"|"file"}`.
   Response: `upload_id`, `part_size`, `part_count`, `expires_in`.
2. `POST /api/releases/upload?upload_id=...&part=0` archive chunk bytes,
   `Content-Type: application/octet-stream`, `X-Content-SHA256: <part SHA256>`.
   Fixed-sized parts, exact declared total, archive SHA256, bounded tar/manifest
   contents, complete notices and final ELF machine are verified server-side. Matching retries of a part are idempotent.
3. `POST /api/releases/upload` JSON `{operation:"complete",upload_id}` re-reads
   all private SDK objects, checks the full SHA256/size and architecture, and
   adds a **draft** archive. It does not publish or select latest. For an existing
   legacy published version only, an archive can be attached when its executable
   is identical to that version's immutable binary and its notices match exactly;
   no binary, release profile, publication timestamp or latest pointer is changed.
4. `GET /api/releases/:version?draft=1` permits draft review without auth.
5. `POST /api/releases/:version/publish` requires both architectures, rechecks
   their bytes, freezes the release and atomically changes latest. Published
   version bytes cannot be replaced or deleted through this API. An additive,
   verified same-executable archive attachment is the sole legacy-format migration;
   see ARCHIVE-DISTRIBUTION.md for metadata compatibility details.
6. `POST /api/releases/:version/rollback` selects an existing published version;
   it does not mutate that version or delete newer releases.
7. `DELETE /api/releases/:version` removes a draft catalog entry only. Published
   releases, including the current one, are always protected.

The logical release layout is `releases/version/{architecture.tar.gz,metadata.json}`
and `latest.json`; actual storage uses private chunk objects referenced by the
catalog, not a fake filesystem. Draft deletion/expired sessions can leave private
unreferenced objects: do not delete storage by prefix or run an unreviewed GC.
A future GC must prove non-reference against the catalog before deleting objects.
Interrupted completion may require starting a new upload session. Neither issue
makes incomplete bytes public; operational cleanup is not falsely claimed.

## Release client workflow

Build and test native ARM64 and x86_64 Mozhi on their actual targets first. Do
not relabel 3.10/3.11, execute unverified downloads, or publish test ELF fixtures.
Provide complete original runtime/dependency license notices, accurate profile
notes and the correct `--smoke-mode` (`run` for native 3.12). No automatic release
seeding occurs. From the repository:

```
node site/agent/releases.mjs upload --version 3.12.0 --arch linux-aarch64 --file PATH --notes NOTES --notices LICENSES --channel experimental
node site/agent/releases.mjs upload --version 3.12.0 --arch linux-x86_64 --file PATH --notes NOTES --notices LICENSES --channel experimental
node site/agent/releases.mjs inspect --version 3.12.0
# A separate, deliberate authorization:
node site/agent/releases.mjs publish --version 3.12.0
node site/agent/releases.mjs rollback --version PREVIOUS_PUBLISHED_VERSION
```

### Version-pinned 3.12.0 command

The `release:3.12` script pins `--version 3.12.0`; it needs no API key and
never publishes automatically:

```bash
# These are unchanged SHA256-pinned native release archives, not raw ELF files.
npm --prefix site run release:3.12 -- upload --arch linux-x86_64 --file /path/to/mozhi-3.12.0-linux-x86_64.tar.gz --notes /path/to/notes.txt --notices /path/to/licenses.txt --channel experimental
npm --prefix site run release:3.12 -- upload --arch linux-aarch64 --file /path/to/mozhi-3.12.0-linux-aarch64.tar.gz --notes /path/to/notes.txt --notices /path/to/licenses.txt --channel experimental
npm --prefix site run release:3.12 -- inspect
# Only after reviewing both archives and separately approving publication:
# npm --prefix site run release:3.12 -- publish
```

Commands default to production, which must have the API deployed first. For a verified deploy preview, append its explicit `--origin` to each command.
The current PR15 preview has unresolved real-provider CAS/cleanup failures;
do not run archive attachment or publication until its readiness gate is stable. The client
sends no Authorization header. No environment key setup is needed. Do not send
database credentials to the release client. `--origin` accepts an HTTPS deployment
origin; redirects are rejected.
Native runtime version/startup execution remains a publisher/installer check;
the backend **never executes arbitrary uploaded binaries**.

## Explicit workflow publication and live result

Only an owner-approved manual dispatch with `release_312=true` runs publication;
ordinary PR checks never seed or publish releases. The dispatch defaults to the
PR13 preview API. Both native preflight jobs must pass before the script verifies
archive hashes, complete notices and draft metadata, then explicitly publishes.
It never overwrites existing architecture files. An existing published 3.12.0 is
reviewed against the pins and downloaded, not republished. A mismatching existing
release fails closed.

The owner-approved real upload/publication succeeded. Run
https://github.com/crossberry-in/mozhi/actions/runs/46610422710
passed all five executed jobs, including downloads from versioned/latest URLs,
exact byte sizes and hashes, and downloaded-binary version/smoke execution on
actual x86_64 and ARM64. The release is experimental 3.12.0, not stable.
See VALIDATION.md for exact hashes, earlier failures and remaining production,
installer migration, previous-version/rollback and length-header limitations.

## Testing and readiness

`node --test server/distribution.test.mjs` uses the **real installed NxDB SDK**
against an explicitly labeled local HTTP contract fixture backed by real SQLite.
It tests SDK serialization, auth headers, private storage, checksums, ELF machines,
keyless manual publication, immutable releases, rollback, streaming, validation,
traversal and sanitized errors. It is **not** live NxDB authentication/storage
verification. A healthy deployed `/api/health` proves explicit live authentication,
schema setup and the private 1 MiB storage round trip; a real upload/publish/rollback round trip is still
required before claiming complete production integration. Never publish fixture
binaries for this purpose. Keep the existing proven downloads until that gate.

No Python backend exists under site/; unrelated Python compiler/release/test
utilities remain untouched. The backend, client and tests here are all Node.js.


## Archive delivery migration (not yet deployed)

See **ARCHIVE-DISTRIBUTION.md**. The official upload client rejects raw `.bin`;
metadata advertises `.tar.gz` with a distinct inner `executable` identity.
`install.sh` downloads from the Mozhi/NxDB route, verifies the archive before
extracting only the canonical executable to stdout, then checks its SHA256,
CPU, version and startup before atomic activation. Existing pinned archives and
binaries were not modified or repacked. Production is still blocked on the
separate CAS/cleanup issue recorded in CAS-VALIDATION.md. Historical successful
raw-binary release runs below are not evidence of archive deployment.


## Official APT distribution (separate authenticated trust boundary)

See **APT-PLAN.md** and **APT.md** for the implemented signed snapshot service,
Debian builders/validators, operator workflow, real isolated APT tests, signing
key custody, preview checks and remaining activation prerequisites. Public
`/apt/*` is read-only; missing signing configuration/stable publication fails
closed. No official stable repository or trust root has been fabricated. The
existing shell installer, direct artifacts and legacy API contracts are unchanged.

## Provider-neutral live database status

`GET /api/database/health` uses the same forced connection, authentication,
private-storage and concurrent atomic-update capability gates as `/api/health`.
Its public payload uses `database: "connected"` and `database_*` errors; SDK
branding is omitted. The legacy health endpoint/contract and internal SDK,
configuration names and diagnostics remain compatible. This is not a shortcut
around the atomicity gate: any failed critical capability still returns 503.

`node site/agent/database-live.mjs https://deploy-preview-15--cbmz.netlify.app`
checks real deployed endpoints independently and reports every failure rather
than stopping at health. The workflow job **Live database endpoints (no release
writes)** uses no fixture server. Health performs bounded temporary database and
private-storage probes, not release uploads/publications. Availability checks
are not signature or native APT installation certification.

### Local app against a real remote database

Set `NXMIRROR_APP_DB_ID` and `NXMIRROR_APP_DB_PASSWORD` privately in the process
shell environment (never paste credentials into source, browser code, command
examples or Git), then run from the repository root:

```sh
npm run test:database:local --prefix site
```

This uses the installed official SDK, explicitly verifies `connectInfo()` and
`SELECT 1 AS connected`, starts a temporary local HTTP app on an OS-selected port,
and checks the actual application handlers. No fixture server or simulated SQL
is used. The HTTP server is stopped afterwards. It logs only fixed-shape status
fields, never credentials, provider messages or query rows. Health may initialize
application tables and run temporary capability probes; no user table is queried
and no release upload, publication or rollback is requested. `ready` describes
database connection/SQL and core app health/catalog; `distribution_ready` also
requires a published release and configured/active APT distribution. An empty
catalog or missing signing configuration is not proof of a failed SQL connection.

The local test requires outbound HTTPS access to the SDK's actual service host.
A workspace outbound allowlist can cause `network_error` before authentication;
that does not prove the supplied credentials are invalid. There is no fallback
that replaces the real database with a test fixture or disables TLS checks.
