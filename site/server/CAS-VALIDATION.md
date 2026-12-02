# NxDB CAS / readiness repair

## Investigation and limits of the root-cause claim

The previous production readiness run 46616191421 returned
`nxdb_concurrent_cas_probe_failed`, while published reads could succeed on a
previously initialized Function instance. The old implementation:

- submitted two **identical** conditional UPDATE requests and required SDK
  `changes` to be exactly 0 and 1;
- did not have a per-contender identity or a statement-bound returned row;
- used `Promise.all`, so cleanup could start while another request still ran;
- cached successful startup verification indefinitely per Function instance;
- did not verify deletion actually removed the probe row/object;
- assigned the object ID only after validating visibility, leaking a failed
  visibility-probe upload; and created CAS rows outside the cleanup try/finally;
- used the SDK timeout alone. In inspected nxmirror-db 1.1.1 source its request
  timer is cleared after response headers, before text/arrayBuffer body reads.
  Its 429 retry branch can replay POSTs, so ambiguous mutations were not under
  explicit application retry control.

The SDK's query method forwards the provider's `changes` field (defaulting to
zero). That scalar alone does not prove independent statement outcomes in the
presence of provider connection-scoped reporting or identical-request coalescing.
The failure path is reproduced in the real-SDK HTTP/SQLite fixture with deliberately
misreported counters: atomic RETURNING has one winner even when all counters say
one. **This does not claim direct observation of the closed provider's internal
implementation or the exact historic production counter values.** Reading its
GitHub repository via the configured integration returned HTTP 403. Production
server logs now distinguish returned winners, reported counters and persisted
owner/revision, without logging database credentials or IDs.

## Changes and atomic proof

Every conditional catalog/claim/part write now uses SQL `RETURNING`, not the
`changes` field. Catalog UPDATE predicates still include the revision and return
both the exact committed JSON and new revision; a mismatching row fails closed.
Conflicts reread current state and retry at most eight times with capped
exponential backoff and an overall 25-second catalog deadline.

The private v2 probe runs eight distinct contenders against one revision-zero
row, with a unique UUID owner parameter per contender. Exactly one statement
must return `{id, revision:1, owner:<that contender>}`, and a subsequent SELECT must
show precisely that owner's revision-one row. Truncated, malformed, multiple or
mismatching results are failures. The real SDK is retained, pinned at 1.1.1.
There is no substituted SDK, fake health response or disabled atomic check.

`GET /api/health` forces a fresh complete proof (overlapping calls in one instance
join the same in-flight proof). Mutations use a maximum 30-second successful
readiness lease, invalidated on backend failure. Published read-only metadata and
integrity-checked downloads need connectivity, not mutation readiness, so a probe
outage does not unnecessarily remove existing published content. No release API
body schema or binary/checksum is changed. Successful health adds the diagnostic
header `X-Mozhi-CAS-Proof: returning-owner-v2`; all responses add `X-Request-ID`.

## Configuration, deadlines and retries

- Original database environment names and NXDB_ID/NXDB_TOKEN remain supported.
  Two configured, different database IDs fail closed instead of silently mixing
  aliases. An explicit connected database ID, when supplied by the provider,
  must match the configured ID. Password/token values are never logged.
- Configuration diagnostics log only the source role, deployment context and
  namespace tag, not database identity/password/token values or hashes.
- SDK automatic retries are zero. An outer eight-second per-operation deadline
  also bounds response-body reads. Only idempotent reads/deletes retry (at most
  three attempts, exponential 100/200 ms backoff); ambiguous CAS/upload POSTs
  are never blindly replayed. Connect setup has a 12-second deadline, proof
  work 25 seconds and cleanup/recovery an independent eight-second budget.
- A timed-out underlying SDK mutation is tracked until it actually settles.
  Readiness is quarantined while it is pending; the code does not pretend that
  Promise.race cancels a remote write. As with any failed remote HTTP mutation,
  the caller must not infer non-commit from a network error. Lost/5xx mutation
  responses retain a ten-minute ambiguity window and their durable probe intent
  before recovery; safe deletes instead retry and verify absence.
- Logs contain fixed operation stages, attempt/duration/status, request UUID,
  probe-run UUID, numeric counters, persisted revision and boolean owner-match /
  cleanup results. No provider error messages, raw SQL, payloads, storage IDs,
  internal paths, database IDs, passwords or tokens are logged.

## Temporary records and cleanup

A UUID-only row in `mozhi_distribution_probes_v2` is inserted **before** the
private random 1 MiB upload. That durable intent identifies only the exact
`mozhi-distribution-system/probes-v2/<UUID>` folder and `capability.bin` filename.
The documented SDK `storage.list({folder})` is used for scoped discovery if an
upload response was lost. All discovered records must match the exact folder and
filename before deletion. Cleanup verifies download returns 404, the exact folder
is empty, the temporary SQL row is deleted and a SELECT returns no row. A success
acknowledgement is insufficient. Any cleanup failure makes health fail.

`Promise.allSettled` and pending-operation tracking prevent early cleanup racing
an outstanding contender. Same-instance cleanup debt is recovered before a new
proof. A bounded batch of stale intents older than ten minutes can be recovered
by later instances, including after serverless termination. More than ten stale
intents fails closed after bounded cleanup; repeat invocations drain the backlog.
There is no global/prefix deletion, no release-object GC, and no deletion of the
old v1 table's un-timestamped records (their inactivity cannot be safely inferred).
Recovery requires a subsequent invocation; it is not an always-running janitor.

## Tests and deployment evidence

Local distribution suite with the actual pinned x86_64 archive: **31/31 passed**,
none skipped. Static export tests **12/12 passed**; production build passed.

Regression coverage includes eight independent SDK worker threads with a start
barrier, six concurrent catalog edits with deliberately incorrect changes counts,
non-atomic provider simulation, fresh health checks on warm instances, public /
corrupted storage responses, ignored deletes, late upload completion, SDK body
stall timeouts, bounded transient read retries, recovery, exact temporary cleanup,
unchanged published reads under failed readiness and conflicting environment IDs.
The HTTP contract fixture uses the actual installed official SDK and real SQLite;
it is not a claim of remote provider testing.

Live preview and native CI passed at `c8e28f6`:
https://github.com/crossberry-in/mozhi/actions/runs/46727932779
Both native CPU jobs and real deployed preview readiness succeeded **in that run**. The live job
requires the new `returning-owner-v2` header, so an older cached success cannot
satisfy the gate. However subsequent preview runs **failed**, so this is not a stable readiness
claim: run 46728402411 reported `nxdb_storage_probe_cleanup_failed`; run
46728894318 at `b0b31ff` reported `nxdb_concurrent_cas_probe_failed`. Both native
CPU jobs still passed. **Production merge/deployment is blocked** until these
real-provider failures are understood. Health remains fail-closed. Read-only
live production verification has not been run with these undeployed changes.
Additional fixed-shape statement diagnostics and per-attempt request IDs identify
the matching server logs without publishing provider records or credentials.
 `verify-backend.mjs` performs only GETs: concurrent health checks with
new proof headers/request IDs, unchanged latest metadata, pinned raw binary hashes
and complete unchanged install.sh bytes. It uploads/publishes no releases.

Latest correlated preview run **46729454652**, code `3d67745`, confirms that the
new implementation is actually deployed (`X-Mozhi-Backend-Revision:
cas-returning-v2`). Both native jobs passed, but all four live attempts failed:

- CAS: `bfbf1b67-744e-4b0d-9721-b1ba3187266a`
- CAS: `c6bb7fb4-428a-427e-96c8-5eb87e7b7d2c`
- CAS: `8efdb882-54c2-4640-8e2e-b6e19643840e`
- Cleanup: `e56bb209-164e-46f4-a82a-6821496ee012`

These request IDs can be matched against Netlify `distribution` Function JSON
logs, particularly `nxdb_cas_statement_invalid`, `nxdb_concurrent_cas_result`,
`nxdb_probe_cleanup_failed` and `nxdb_operation_failed`. The deployment has no
missing configuration roles. This does not prove that the configured database
is the intended production identity; environment values/Netlify control-plane
logs were not accessible in this session. No merge or production deploy was
performed. The changes are a tested hardening implementation, **not yet a
completed live-provider repair**. The next investigation requires those safe
server-side diagnostics; do not send credentials or raw provider data.


Subsequent archive-delivery revision `6757caf` passed live preview readiness in
run 46825809465; both native CPU suites passed as well. This is one later
successful run, not a claim that the prior provider failures are explained.
No production merge/deploy or actual archive release writes were performed.
See ARCHIVE-DISTRIBUTION.md for the format migration and its separate tests.


During the requested deployment attempt, diagnostic run 46826807739 at 9b87678
proved the new code was serving requests, but its first health attempt timed
out a SQL query at the four-second operation limit; cleanup correctly reported
`nxdb_probe_cleanup_pending`, then following requests stayed quarantined.
The operation and official SDK header limits are now eight seconds, retaining
all existing whole-probe (25s), cleanup (8s), CAS, no-mutation-retry and unknown-
outcome safety gates. This addresses an observed premature timeout, not proof
that the separate earlier provider CAS failures are resolved.
Preview-only fixed-shape diagnostic headers contain counters/booleans/fixed
codes, no provider records/IDs/tokens, and are never exposed in production.

## Requested production deployment: confirmed live CAS contract violation

User explicitly authorized deployment and archive upload. Pre-deployment checks
were run at `d5c5641`, including a separate workflow_dispatch gate, rather than
promoting the earlier isolated success. Production was **not** merged/deployed
and **no** release archive was uploaded or published because the gate failed.

Read-only release preflight run:
https://github.com/crossberry-in/mozhi/actions/runs/46827211013

- Both native ARM64/x86_64 SDK + actual archive installer suites passed.
- Exact served preview install.sh byte comparison passed.
- Repeated live readiness failed. The diagnostic code revision was confirmed as
  `cas-returning-v3-diag`. Each contender still uses its distinct owner token;
  a returned winner has already passed strict id/revision/that-owner equality.

| Health request ID | Competing statements | Valid RETURNING winners | Persisted rows | Persisted revision | Cleanup |
| --- | --- | --- | --- | --- | --- |
| 10ca6854-3acc-4162-9e28-5a6a8a830301 | 8 | 7 | 1 | 1 | completed |
| 9a88b9e8-bcd4-43d9-8ad6-803a6a2496c1 | 8 | 8 | 1 | 1 | row absence verification failed |
| 5fc03652-61ec-48d5-8e73-a770d1a5fcb3 | 8 | 7 | 1 | 1 | SQL operation timeout |
| a382ee95-1d03-466a-a6e4-dc2627ea5998 | 8 | 8 | 1 | 1 | completed |

The final response reported `nxdb_concurrent_cas_probe_failed`. In the eight-
winner attempts the provider changes counters were also all 1, but they were
**not used to decide winners**. The per-statement owner proofs themselves show
the violation. Thus the current remote API does not provide the required atomic
conditional-update contract: competing writes can all report success against
revision zero while only one revision-one state remains. This is stronger than
the earlier local bad-counter reproduction. It does not identify the provider's
internal implementation or prove the exact cause of historical v1 failures.

Increasing operation timeouts did not solve this actual multiwinner failure.
Do not increase them further as a supposed CAS fix, serialize only this client's
probe, replace the proof with affected-row counters, bypass readiness, or retry
until one isolated success to justify a release. The NxDB SQL write/commit path
must provide cross-request/cross-instance atomic updates (and acknowledged
cleanup must remain visible). A per-Function JavaScript mutex cannot guarantee
that. Upstream provider source/control-plane access was not available here.

The archive publisher now also requires the served installer to equal the exact
archive-aware source bytes **before any release mutation**, so a partial backend
rollout cannot switch release metadata under an old shell. The workflow's optional
post-upload verifier waits for the explicit publication/attachment job; read-only
readiness and source delivery can be checked separately without release writes.
Latest local full distribution suite: **41/41 passed**, no skips. The relevant
website CI at `d5c5641`, run 46827208831, passed. PR15 remains open, not merged.
