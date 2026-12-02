// Safety adapter around the real nxmirror-db SDK, not an alternate transport.
import { AsyncLocalStorage } from "node:async_hooks";
import { randomBytes, randomUUID, createHash } from "node:crypto";
import { setTimeout as delay } from "node:timers/promises";

export class Failure extends Error {
  constructor(status, code) {
    super(code);
    this.status = status;
    this.code = code;
  }
}
const fail = (code) => {
  throw new Failure(503, code);
};
const hash = (b) => createHash("sha256").update(b).digest("hex");
const UUID = /^[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}$/;
export const PROBE_TABLE = "mozhi_distribution_probes_v2";
export const PROBE_SCHEMA = `CREATE TABLE IF NOT EXISTS ${PROBE_TABLE}(id TEXT PRIMARY KEY,revision INTEGER NOT NULL,owner TEXT NOT NULL,created INTEGER NOT NULL);`;
const folderFor = (id) => `mozhi-distribution-system/probes-v2/${id}`;
const statusOf = (e) => (Number.isInteger(e?.status) ? e.status : null);
function transient(e) {
  return (
    e?.code === "network_error" ||
    e?.code === "nxdb_operation_timeout" ||
    statusOf(e) === 429 ||
    statusOf(e) >= 500
  );
}

export function createGuard({
  log,
  operationMs = 8000,
  backoffMs = 100,
  uncertaintyMs = 600000,
  sleep = delay,
} = {}) {
  const scope = new AsyncLocalStorage();
  const pending = new Map();
  const uncertain = new Map();
  const note = log ?? (() => {});
  const hasPending = (owner) => {
    for (const [key, until] of uncertain)
      if (Date.now() >= until) uncertain.delete(key);
    return [...pending.values(), ...uncertain.keys()].some(
      (value) => owner === undefined || owner === value,
    );
  };
  const backoff = (attempt) => sleep(Math.min(800, backoffMs * 2 ** attempt));
  async function call(stage, action, { retry = false, mutation = false } = {}) {
    const context = scope.getStore() ?? {};
    for (let attempt = 0; attempt < (retry ? 3 : 1); attempt++) {
      const started = Date.now();
      const budget = Math.min(
        operationMs,
        (context.deadline ?? Infinity) - started,
      );
      if (budget <= 0) fail("nxdb_operation_timeout");
      let timer;
      const task = Promise.resolve().then(action);
      try {
        const result = await Promise.race([
          task,
          new Promise((_, reject) => {
            timer = setTimeout(
              () => reject(new Failure(503, "nxdb_operation_timeout")),
              budget,
            );
          }),
        ]);
        return result;
      } catch (error) {
        const unknownOutcome = (reason) => {
          if (
            mutation &&
            !retry &&
            (reason?.code === "network_error" ||
              (statusOf(reason) >= 500 && !(reason instanceof Failure)))
          ) {
            uncertain.set(
              context.owner ?? "mutation",
              Date.now() + uncertaintyMs,
            );
            note({
              event: "nxdb_mutation_outcome_unknown",
              stage,
              quarantine_ms: uncertaintyMs,
            });
          }
        };
        if (error?.code === "nxdb_operation_timeout" && mutation) {
          // A race timeout cannot cancel an SDK body read. Late success is
          // recoverable; a lost/failed reply keeps the durable intent until the
          // stale safety window, rather than assuming remote non-commit.
          pending.set(task, context.owner ?? "mutation");
          task.then(
            () => pending.delete(task),
            (reason) => {
              pending.delete(task);
              unknownOutcome(reason);
            },
          );
        } else unknownOutcome(error);
        note({
          event: "nxdb_operation_failed",
          stage,
          attempt: attempt + 1,
          duration_ms: Date.now() - started,
          provider_status: statusOf(error),
          code:
            error instanceof Failure
              ? error.code
              : transient(error)
                ? "provider_transient"
                : "provider_rejected",
        });
        if (
          !retry ||
          !transient(error) ||
          attempt === 2 ||
          (context.deadline ?? Infinity) <=
            Date.now() + backoffMs * 2 ** attempt
        )
          throw error;
        await backoff(attempt);
      } finally {
        clearTimeout(timer);
      }
    }
  }
  function wrap(raw) {
    return {
      query: (sql, params = []) =>
        call("sql_query", () => raw.query(sql, params), {
          retry:
            /^\s*SELECT\b/i.test(sql) ||
            sql === `DELETE FROM ${PROBE_TABLE} WHERE id=?`,
          mutation: !/^\s*SELECT\b/i.test(sql),
        }),
      exec: (sql) =>
        call("schema_setup", () => raw.exec(sql), { mutation: true }),
      connectInfo: () =>
        call("connect_info", () => raw.connectInfo(), { retry: true }),
      storage: {
        upload: (options) =>
          call("storage_upload", () => raw.storage.upload(options), {
            mutation: true,
          }),
        download: (id) =>
          call("storage_download", () => raw.storage.download(id), {
            retry: true,
          }),
        delete: (id) =>
          call("storage_delete", () => raw.storage.delete(id), {
            retry: true,
            mutation: true,
          }),
        list: (options) =>
          call("storage_list", () => raw.storage.list(options), {
            retry: true,
          }),
      },
    };
  }
  return {
    call,
    wrap,
    hasPending,
    backoff,
    scope: (owner, deadline, fn) => scope.run({ owner, deadline }, fn),
  };
}

// RETURNING rows belong to this statement. Driver/provider `changes` can be
// connection-scoped or coalesced; it is diagnostic only, never a CAS authority.
export function returned(result, expected, code = "nxdb_cas_result_invalid") {
  if (
    result?.truncated ||
    !Array.isArray(result?.rows) ||
    result.rows.length > 1
  )
    fail(code);
  if (!result.rows.length) return false;
  for (const [key, value] of Object.entries(expected)) {
    if (result.rows[0][key] !== value) fail(code);
  }
  return true;
}

export function createProbes({
  guard,
  log,
  workers = 8,
  probeMs = 25000,
  cleanupMs = 8000,
  staleMs = 600000,
} = {}) {
  const ownDebt = new Set();
  const note = log ?? (() => {});
  async function cleanup(db, id) {
    if (!UUID.test(id)) fail("nxdb_probe_cleanup_scope_invalid");
    if (guard.hasPending(id)) fail("nxdb_probe_cleanup_pending");
    const folder = folderFor(id);
    let files;
    try {
      files = await db.storage.list({ folder });
    } catch (error) {
      if (statusOf(error) !== 404) throw error;
      files = [];
    }
    if (!Array.isArray(files) || files.length > 4)
      fail("nxdb_storage_probe_cleanup_failed");
    for (const file of files) {
      // Never delete by prefix, untrusted object id, or a shared folder.
      if (
        typeof file.id !== "string" ||
        !file.id ||
        file.folder !== folder ||
        file.filename !== "capability.bin"
      )
        fail("nxdb_probe_cleanup_scope_invalid");
      try {
        await db.storage.delete(file.id);
      } catch (e) {
        if (statusOf(e) !== 404) throw e;
      }
      try {
        await db.storage.download(file.id);
        fail("nxdb_storage_probe_cleanup_failed");
      } catch (e) {
        if (statusOf(e) !== 404) throw e;
      }
    }
    let remaining;
    try {
      remaining = await db.storage.list({ folder });
    } catch (error) {
      if (statusOf(error) !== 404) throw error;
      remaining = [];
    }
    if (!Array.isArray(remaining) || remaining.length !== 0)
      fail("nxdb_storage_probe_cleanup_failed");
    // All competitors have settled at the guarded boundary; timed-out mutations
    // keep this row for recovery instead of claiming cleanup while writes run.
    if (guard.hasPending(id)) fail("nxdb_probe_cleanup_pending");
    await db.query(`DELETE FROM ${PROBE_TABLE} WHERE id=?`, [id]);
    const row = await db.query(`SELECT id FROM ${PROBE_TABLE} WHERE id=?`, [
      id,
    ]);
    if (row.truncated || row.rows.length !== 0)
      fail("nxdb_probe_record_cleanup_failed");
    ownDebt.delete(id);
    note({
      event: "nxdb_probe_cleanup_verified",
      storage_objects_removed: files.length,
      temporary_rows_remaining: 0,
    });
  }
  async function recover(db) {
    if (guard.hasPending()) fail("nxdb_operation_pending");
    const recoveryDeadline = Date.now() + cleanupMs;
    const stale = await guard.scope("recovery", recoveryDeadline, () =>
      db.query(
        `SELECT id FROM ${PROBE_TABLE} WHERE created<? ORDER BY created LIMIT 11`,
        [Date.now() - staleMs],
      ),
    );
    if (stale.truncated) fail("nxdb_probe_cleanup_backlog");
    for (const id of new Set([
      ...ownDebt,
      ...stale.rows.slice(0, 10).map((row) => row.id),
    ])) {
      await guard.scope(id, recoveryDeadline, () => cleanup(db, id));
    }
    if (stale.rows.length > 10) fail("nxdb_probe_cleanup_backlog");
  }
  async function run(db) {
    await recover(db);
    const id = randomUUID();
    const probeRun = randomUUID();
    const started = Date.now();
    let primary;
    let intentStarted = false;
    try {
      await guard.scope(id, started + probeMs, async () => {
        // Intent precedes the upload, so a lost upload response remains safely
        // discoverable by exact unique folder on a later cold/warm invocation.
        ownDebt.add(id);
        intentStarted = true;
        const inserted = await db.query(
          `INSERT INTO ${PROBE_TABLE}(id,revision,owner,created) VALUES(?,0,'',?) RETURNING id`,
          [id, Date.now()],
        );
        if (!returned(inserted, { id }))
          fail("nxdb_probe_record_insert_failed");
        const probe = randomBytes(1024 * 1024);
        const stored = await db.storage.upload({
          path: `${folderFor(id)}/capability.bin`,
          file: probe,
          mime: "application/octet-stream",
          public: false,
        });
        if (
          typeof stored?.id !== "string" ||
          !stored.id ||
          stored.public === true
        )
          fail("nxdb_private_storage_probe_failed");
        const bytes = Buffer.from(await db.storage.download(stored.id));
        if (bytes.length !== probe.length || hash(bytes) !== hash(probe))
          fail("nxdb_storage_integrity_probe_failed");
        const candidates = Array.from({ length: workers }, () => randomUUID());
        // Unique owner parameters also prevent identical-request coalescing
        // from making one result look like two separate competing statements.
        const outcomes = await Promise.allSettled(
          candidates.map((owner) =>
            db.query(
              `UPDATE ${PROBE_TABLE} SET revision=revision+1,owner=? WHERE id=? AND revision=0 RETURNING id,revision,owner`,
              [owner, id],
            ),
          ),
        );
        const rejected = outcomes.find(
          (outcome) => outcome.status === "rejected",
        );
        if (rejected) throw rejected.reason;
        const winners = [];
        const changes = [];
        for (const [index, outcome] of outcomes.entries()) {
          const result = outcome.value;
          changes.push(
            typeof result.changes === "number" ? result.changes : null,
          );
          try {
            if (
              returned(
                result,
                { id, revision: 1, owner: candidates[index] },
                "nxdb_concurrent_cas_probe_failed",
              )
            )
              winners.push(candidates[index]);
          } catch (error) {
            note({
              event: "nxdb_cas_statement_invalid",
              probe_run_id: probeRun,
              worker_index: index,
              returned_rows: Array.isArray(result?.rows)
                ? result.rows.length
                : null,
              truncated: !!result?.truncated,
              id_matches: result?.rows?.[0]?.id === id,
              owner_matches: result?.rows?.[0]?.owner === candidates[index],
              revision_type: typeof result?.rows?.[0]?.revision,
              revision_one: result?.rows?.[0]?.revision === 1,
              reported_changes:
                typeof result?.changes === "number" ? result.changes : null,
            });
            throw error;
          }
        }
        const persisted = await db.query(
          `SELECT id,revision,owner FROM ${PROBE_TABLE} WHERE id=?`,
          [id],
        );
        const verified =
          winners.length === 1 &&
          !persisted.truncated &&
          persisted.rows.length === 1 &&
          persisted.rows[0].id === id &&
          Number(persisted.rows[0].revision) === 1 &&
          persisted.rows[0].owner === winners[0];
        note({
          event: "nxdb_concurrent_cas_result",
          probe_run_id: probeRun,
          workers,
          returning_winners: winners.length,
          reported_changes: changes,
          persisted_rows: persisted.rows.length,
          persisted_revision: Number.isSafeInteger(
            Number(persisted.rows[0]?.revision),
          )
            ? Number(persisted.rows[0].revision)
            : null,
          owner_matches: verified,
          duration_ms: Date.now() - started,
        });
        if (!verified) fail("nxdb_concurrent_cas_probe_failed");
      });
    } catch (error) {
      primary = error;
      note({
        event: "nxdb_probe_failed",
        probe_run_id: probeRun,
        code: error instanceof Failure ? error.code : "provider_probe_error",
      });
    }
    if (intentStarted) {
      try {
        await guard.scope(id, Date.now() + cleanupMs, () => cleanup(db, id));
      } catch (error) {
        note({
          event: "nxdb_probe_cleanup_failed",
          probe_run_id: probeRun,
          code:
            error instanceof Failure ? error.code : "provider_cleanup_error",
        });
        // Cleanup failure is critical even when the round trip/CAS succeeded.
        throw new Failure(503, "nxdb_storage_probe_cleanup_failed");
      }
    }
    if (primary) throw primary;
    note({
      event: "nxdb_readiness_verified",
      probe_run_id: probeRun,
      workers,
      cleanup_verified: true,
      duration_ms: Date.now() - started,
    });
  }
  return { run, recover };
}
