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
mz_API_KEY=<independent random upload key, at least 32 characters>
NODE_ENV=production
MAX_UPLOAD_SIZE=16777216
```

`mz_API_KEY` is case-sensitive and belongs only to the Mozhi HTTP API, not
`NxDB.connect()`. Set it privately in both Netlify Functions and the release
client environment. No legacy upload-key environment alias or hardcoded default
is accepted. After this rename, configure `mz_API_KEY` in every deployment
context you use and redeploy; otherwise readiness fails closed with the
`upload_authentication` missing role. Previously passing preview checks do not
verify this new environment configuration.

The user's official SDK example is also supported: `NXDB_ID` plus `NXDB_TOKEN`
can replace the database-ID/password pair. If both forms are present the explicit
NXMIRROR database password form takes precedence. Database tokens need SQL,
schema and files permissions. mz_API_KEY is still independently required;
it must not be reused as the database token or password. Missing configuration
responses identify only fixed role names, never values or database identifiers.

Production requires a random upload key of at least 32 characters. Short test
keys such as `mztest` are not accepted, and there is no hardcoded key or public
frontend setting. `/api/health` is public readiness only; upload requests go to
`POST /api/releases/upload` with the separate Bearer key.

The database password and upload key must be different. No secret values belong
in Git, command-line arguments, frontend bundles, test reports or chat. The SDK
receives only the configured database password or token for database
authentication; the public agent API uses the separate Bearer key. No credential/API-base override is exposed through HTTP.

## Deployment

`netlify.toml` keeps the static Next.js export and adds one Node.js Netlify
Function. It uses web Request/Response streams, not a persistent server or local
disk. Netlify's documented buffered request limit is 6 MB (~4.5 MB binary), and
streamed responses are limited to 20 MB/60 seconds. Therefore uploads use <=1 MiB
parts and public downloads stream verified parts, capped at 16 MiB and a 45-second
application deadline. SDK download still buffers **one part**. Slow remote storage
can terminate a stream; clients must verify the final file checksum and retry.
Public downloads do not reveal storage URLs, object IDs, database IDs or keys.

Cold initialization validates configuration, authenticates explicitly and creates
namespaced tables. It then uploads, downloads, SHA256-verifies and deletes a
private 1 MiB capability-probe object under a random system-only path. This is
not a release, never public, and never changes latest. Health succeeds only after
this actual SDK private storage round trip passes; a cleanup failure fails closed.
The probe runs once per cold service instance, not once per healthy warm request.
Startup also performs two concurrent conditional SQL updates on a private random
probe row: exactly one must win, the persisted revision must be one, and the row
is then deleted. CAS failure prevents the backend claiming publishing readiness.
This is a real-provider concurrency smoke check, not exhaustive load certification. Existing/unrelated database tables are not changed. A single
SQLite compare-and-swap catalog UPDATE commits immutable published metadata,
latest selection and audit event together. Storage objects remain private and
are not public until referenced by that catalog. Underlying NxDB concurrent
write durability must be verified on the actual deployment, not inferred from
SDK construction or the local contract fixture.

Limits: 100 catalog releases, 512 KiB catalog, 8 KiB release notes, 32 KiB legal
notices, one-hour upload sessions, 120 authenticated requests/minute/IP (SQL
counter), 240 total requests/minute/IP/domain at Netlify. Catalog exhaustion
fails closed rather than removing previous releases. There is one shared upload
role; credential rotation is by deployment environment. Logs include only fixed
action/status codes and request IDs, not provider errors, bodies or credentials.

## API

Public: `GET /api/health`, `/api/releases`, `/api/releases/latest`,
`/api/releases/:version`, `/:version/metadata.json`, `/latest.json`,
`/:version/:architecture.bin`, `/latest/:architecture.bin`.
Only published releases appear publicly. Missing versions/latest return 404.
Published downloads use immutable caching; latest metadata/downloads use no-store.
HEAD is supported for binary URLs; Range is explicitly rejected with 416.

All mutation endpoints require `Authorization: Bearer <mz_API_KEY>`:

1. `POST /api/releases/upload` JSON:
   `{operation:"begin",version,architecture,size,sha256,release_notes,
   license_notices,channel:"stable"|"experimental",smoke_mode:"run"|"file"}`.
   Response: `upload_id`, `part_size`, `part_count`, `expires_in`.
2. `POST /api/releases/upload?upload_id=...&part=0` raw binary,
   `Content-Type: application/octet-stream`, `X-Content-SHA256: <part SHA256>`.
   Fixed-sized parts, exact declared total, SHA256 and final ELF machine are
   verified server-side. Matching retries of a part are idempotent.
3. `POST /api/releases/upload` JSON `{operation:"complete",upload_id}` re-reads
   all private SDK objects, checks the full SHA256/size and architecture, and
   adds a **draft** binary. It does not publish or select latest.
4. `GET /api/releases/:version?draft=1` requires auth and permits draft review.
5. `POST /api/releases/:version/publish` requires both architectures, rechecks
   their bytes, freezes the release and atomically changes latest. Published
   version files/metadata cannot be replaced or deleted through this API.
6. `POST /api/releases/:version/rollback` selects an existing published version;
   it does not mutate that version or delete newer releases.
7. `DELETE /api/releases/:version` removes a draft catalog entry only. Published
   releases, including the current one, are always protected.

The logical release layout is `releases/version/{architecture.bin,metadata.json}`
and `latest.json`; actual storage uses private chunk objects referenced by the
catalog, not a fake filesystem. Draft deletion/expired sessions can leave private
unreferenced objects: do not delete storage by prefix or run an unreviewed GC.
A future GC must prove non-reference against the catalog before deleting objects.
Interrupted completion may require starting a new upload session. Neither issue
makes incomplete bytes public; operational cleanup is not falsely claimed.

## Authorized agent workflow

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

The `release:3.12` script pins `--version 3.12.0`; it contains no credential and
never publishes automatically. On your trusted Bash terminal, load the **same**
strong upload key configured as `mz_API_KEY` in the target Netlify context:

```bash
read -rsp 'Mozhi upload API key: ' mz_API_KEY; printf '\n'
export mz_API_KEY
# These are paths to verified raw ELF binaries, not .tar.gz archives.
npm --prefix site run release:3.12 -- upload --arch linux-x86_64 --file /path/to/linux-x86_64.bin --notes /path/to/notes.txt --notices /path/to/licenses.txt --channel experimental
npm --prefix site run release:3.12 -- upload --arch linux-aarch64 --file /path/to/linux-aarch64.bin --notes /path/to/notes.txt --notices /path/to/licenses.txt --channel experimental
npm --prefix site run release:3.12 -- inspect
# Only after reviewing both binaries and separately approving publication:
# npm --prefix site run release:3.12 -- publish
unset mz_API_KEY
```

Commands default to production, which must have the API deployed first. For the
currently working preview, append
`--origin https://deploy-preview-13--cbmz.netlify.app` to each command. The client
rejects missing keys, keys shorter than 32 characters and header newlines before
making requests. Never use `set -x`, paste the key into source, or send database
credentials to the release client. This does not provision or rotate Netlify
secrets; the operator sets those privately.

Set the upload key privately in the agent environment. `--origin` accepts only a
trusted HTTPS deployment origin; redirects are rejected to prevent leaking keys.
Native runtime version/startup execution remains a publisher/installer check;
the backend **never executes arbitrary uploaded binaries**.

## Testing and readiness

`node --test server/distribution.test.mjs` uses the **real installed NxDB SDK**
against an explicitly labeled local HTTP contract fixture backed by real SQLite.
It tests SDK serialization, auth headers, private storage, checksums, ELF machines,
manual publication, immutable releases, rollback, streaming, auth failure,
traversal and sanitized errors. It is **not** live NxDB authentication/storage
verification. A healthy deployed `/api/health` proves explicit live authentication,
schema setup and the private 1 MiB storage round trip; a real authorized upload/publish/rollback round trip is still
required before claiming complete production integration. Never publish fixture
binaries for this purpose. Keep the existing proven downloads until that gate.

No Python backend exists under site/; unrelated Python compiler/release/test
utilities remain untouched. The backend, client and tests here are all Node.js.
