# Prompt: Fix NxDB cross-request atomic CAS and verified cleanup

Copy the prompt below into the coding agent working in the **NxDB backend repository**, not only the Mozhi consumer repository.

> Status: the remote API contract violation is confirmed. The provider's internal implementation/root cause has not been inspected or established. This document is a repair request, not a claim that the error is fixed.

---

## Task

Investigate and fix the real NxDB SQL write/commit path so concurrent conditional writes are atomic across independent HTTP requests, connections, processes and deployed instances. Also fix any acknowledged-deletion visibility failures found during the investigation.

Implement and test the repair in this backend repository. Do not merely describe a solution, change the consumer's expected result, or make readiness report success. First inspect the actual source, deployment topology and supported database/storage primitives; do not assume a particular engine implementation or invent SDK methods.

The consumer is Mozhi at `https://cbmz.netlify.app`, using the official Node.js `nxmirror-db@1.1.1` SDK with private server-side database credentials. Its production archive rollout is blocked. Do not change credentials, releases or access policies as a workaround.

## Confirmed live evidence

Mozhi pre-deployment workflow:
https://github.com/crossberry-in/mozhi/actions/runs/46827211013

Consumer code revision: `d5c5641` on PR15. Diagnostic implementation header: `cas-returning-v3-diag`.

Eight contenders use **different randomly generated owner tokens**, competing against one newly inserted revision-zero row. Each returned winner is checked against that statement's exact probe ID, revision `1` and unique owner. The provider's `changes` scalar is diagnostic only, not the winner authority.

Observed live results:

| Health request ID | Contenders | Valid statement-bound RETURNING winners | Persisted rows | Persisted revision | Cleanup |
| --- | ---: | ---: | ---: | ---: | --- |
| `10ca6854-3acc-4162-9e28-5a6a8a830301` | 8 | 7 | 1 | 1 | completed |
| `9a88b9e8-bcd4-43d9-8ad6-803a6a2496c1` | 8 | 8 | 1 | 1 | temporary row absence check failed |
| `5fc03652-61ec-48d5-8e73-a770d1a5fcb3` | 8 | 7 | 1 | 1 | SQL timeout during cleanup |
| `a382ee95-1d03-466a-a6e4-dc2627ea5998` | 8 | 8 | 1 | 1 | completed |

Expected: exactly **one** successful RETURNING winner, seven empty results, and one persisted revision-one row owned by that winner.

The final eight-winner request completed cleanup, so cleanup timeouts do not explain away the CAS contract violation. The current remote path can report success for multiple conflicting writes while only one revision-one state remains.

A separate earlier run showed an operation timing out at four seconds. The consumer now uses eight-second SDK/whole-operation limits and bounded probe/cleanup deadlines. Multiwinner failures still occurred after this adjustment. Increasing timeouts alone is not an atomicity repair.

Consumer-side tests against the actual SDK and a real local SQLite HTTP fixture pass, including eight independent worker threads. Both native CPU suites pass. These tests do not certify the real provider; isolated live successes were followed by repeated failures.

## Investigation requirements

1. Trace an authenticated SQL request from routing through database identity resolution, execution, commit, persistence and response serialization. Identify every process/instance and storage boundary involved.
2. Inspect whether requests execute against a common authoritative database or independent downloaded/in-memory snapshots. Check for read-modify-upload database files, per-instance caches, stale replicas, response reuse and request deduplication. These are hypotheses to investigate, not established causes.
3. Inspect transaction and locking semantics. Is any lock scoped only to one JavaScript process, one serverless instance or one host? Does durable storage actually support the locking semantics being relied on?
4. Verify that RETURNING rows and affected-row counts belong to the exact submitted statement, not a prior/cached query or connection-global result. Ensure unique parameter sets are not coalesced together.
5. Verify when success is acknowledged relative to durable commit. A returned result must not claim a committed winner if persistence can later lose its update to another snapshot writer.
6. Inspect database identity/namespace and deployment environment aliases without logging their values. Confirm all requests in one test reach the same intended logical database and consistency domain.
7. Trace DELETE acknowledgement and subsequent reads through caches/replicas. Establish why a temporary record could remain after acknowledged deletion. Do not hide the problem with arbitrary sleeps or broad cleanup.
8. Preserve authentication and tenant isolation. Never log SQL payloads, record contents, passwords, tokens, raw database IDs, signed URLs or authorization headers. Use request IDs, safe fixed stage codes, timings, counts and booleans.

## Required behavior and implementation constraints

- Conditional UPDATE execution and durable commit must be atomic across independent requests/instances for the same logical database.
- All decisions must be based on an authoritative state. Prevent lost updates and stale snapshot overwrites.
- Choose the smallest correct solution supported by the real backend. Depending on the architecture, this may require an authoritative database service, a durable single-writer coordinator, or genuine database transactions/locking. Explain the choice and its failure modes.
- A process-local mutex is not sufficient for multiple serverless instances. SQLite WAL or `BEGIN IMMEDIATE` on separate local snapshot copies does not create shared durable atomicity. Do not claim that it does.
- Any lock/coordinator must address crash recovery, ownership, expiry and stale-writer fencing as applicable. Do not implement a lock using the same already-broken CAS primitive and call that a fix.
- Return only this statement's actual RETURNING rows after the commit guarantee required by the API. Never manufacture a winner or suppress extra winners to make tests pass.
- Acknowledged DELETE must be durably effective and visible to the authoritative subsequent verification read. Clearly define read-after-write consistency and any replica routing changes.
- Keep the existing public SDK/API shapes and database/storage identifiers compatible where possible. If the existing architecture cannot provide the required contract without migration, stop and present a backed-up migration/rollback plan before making destructive or incompatible changes.
- Use bounded timeouts and bounded, backoff-based retries only where semantics permit. Never blindly replay an ambiguously committed mutation. Do not claim an HTTP timeout proves a mutation did not commit.
- No new credentials or sensitive configuration values in source, fixtures, logs or chat. Use the existing secure configuration mechanism.

## Regression and real-provider acceptance tests

Use the official SDK and real SQL engine, not only mocked return values. Also run tests against a deployed candidate backend; local SQLite success alone is insufficient.

### A. Eight-way CAS competition

In an isolated test database/namespace, create a uniquely named test table or use the repository's dedicated test fixture table. For every round generate one probe ID and eight different owner tokens.

The logical statements are:

```sql
-- Use an isolated test table, never an existing application table.
CREATE TABLE cas_probe (
  id TEXT PRIMARY KEY,
  revision INTEGER NOT NULL,
  owner TEXT NOT NULL
);

INSERT INTO cas_probe(id, revision, owner) VALUES (?, 0, '');

-- Start eight independent SDK workers behind a start barrier.
-- Each worker supplies its OWN distinct owner parameter.
UPDATE cas_probe
SET revision = revision + 1, owner = ?
WHERE id = ? AND revision = 0
RETURNING id, revision, owner;

SELECT id, revision, owner FROM cas_probe WHERE id = ?;
```

Adapt fixture creation safely to the repository's test harness. Do not run this generic table name unreviewed in a customer's production database.

For each round require:

- Eight separate SDK connections/workers, all operations settled and accounted for.
- Exactly one statement returns one row with its own owner, the same probe ID and revision `1`.
- Exactly seven statements return no rows; malformed/multiple/mismatched rows are failures.
- A subsequent authoritative SELECT returns exactly one row, revision `1`, matching the one winner.
- Each worker's result is independent even if all provider `changes` counters are deliberately misreported in a separate transport regression.
- Run repeated rounds under normal load and independent multi-process/deployed-instance load. A suggested minimum is 50 isolated rounds per tested topology. Report the actual count, errors and duration; do not retry away failed rounds or accept an average winner count.
- The isolated race test fails on the old implementation and passes on the fix. Preserve its failure witness in the report.

### B. Concurrent catalog-style updates

Run six or more independent read/revision/CAS/retry writers adding distinct entries to a small shared catalog fixture. Retry genuine conflicts within a fixed budget. Require that every acknowledged successful entry remains in the final catalog, with correct revision progression and no silent overwrite.

### C. Cleanup and visibility

- Use unique UUID-owned test rows and exact private object folders.
- Verify object size/hash/visibility during a private round trip.
- After deletion, require object download 404, an empty exact-folder listing and absence of the temporary SQL row in an authoritative SELECT.
- Simulate ignored delete acknowledgements, stale caches/replicas and failed commits; verification must detect them.
- Cover delayed completion, lost response, timeout, instance termination and subsequent bounded recovery. Retain durable cleanup intent when outcome is unknown; do not delete an intent while an operation can still create its object/row.
- Recover only records proven to belong to this test namespace. Never delete customer release objects, whole tables or by broad storage prefix.

### D. Durability, recovery and isolation

- Verify restart/crash behavior and that acknowledged writes remain after reconnecting to another instance.
- Test transient outages and bounded recovery without permanent success/failure promise caching.
- Verify database/tenant isolation, unchanged authentication, correct environment selection and secret-safe logs.
- Confirm a real CAS/cleanup failure remains a failure; never fake readiness or disable checks.

## Deployment and downstream verification

1. Produce the backend patch, automated tests, root-cause explanation and safe migration/rollback notes.
2. Deploy a candidate backend only using the repository's authorized process. Use isolated test data and await commit/cleanup verification.
3. Run repeated real-provider CAS, catalog and cleanup tests. Report the deployed revision and exact pass/fail counts. One successful health response is not sufficient.
4. After upstream verification, ask the Mozhi deployment workflow to rerun its fail-closed preview checks. It must show one winner out of eight and verified cleanup.
5. Only then resume Mozhi production deployment and the already-authorized archive rollout. Do not run Mozhi release upload/publish/rollback/delete from the NxDB backend repair task itself.
6. Mozhi archive publication must first confirm the served archive-aware `/install.sh` is byte-identical to its tested source. Then verify both architecture-specific NxDB `.tar.gz` downloads and archive/inner-executable SHA256 values, native version/smoke checks and unchanged legacy binary identities.

Do not modify Mozhi release binaries, repack or relabel archives, change their pinned checksums, disable its CAS probe, serialize only its test workers, fake HTTP 200, or bypass its private-storage/cleanup checks to unblock publication.

## Deliverable

Return:

- Confirmed backend root cause with relevant source file/function references; distinguish evidence from hypotheses.
- Changed files and why the fix is atomic across deployed instances.
- Local, multiworker/multi-process and real-provider test commands/results.
- Durability, cleanup, tenant isolation and failure/recovery results.
- Deployment revision/status and migration/rollback implications.
- Any remaining blocker stated plainly. If upstream atomicity is still unproven, say so and keep downstream release publication blocked.
