import test from "node:test";
import { readFile } from "node:fs/promises";
import { inspectArchive } from "./release-archive.mjs";
import assert from "node:assert/strict";
import { createServer } from "node:http";
import { DatabaseSync } from "node:sqlite";
import { randomUUID, createHash } from "node:crypto";
import NxDB from "nxmirror-db";
import {
  createService,
  CHUNK_SIZE,
  configuration,
  validateELF,
} from "./distribution.mjs";
const env = {
  NXMIRROR_APP_DB_ID: "nxdb-test-only",
  NXMIRROR_APP_DB_PASSWORD: "fixture-db-password",
  MAX_UPLOAD_SIZE: "16777216",
};
const sha = (b) => createHash("sha256").update(b).digest("hex");
function elf(arch, size = 128) {
  const b = Buffer.alloc(size, 7);
  Buffer.from([127, 69, 76, 70, 2, 1, 1]).copy(b);
  b.writeUInt16LE(3, 16);
  b.writeUInt16LE(arch === "linux-aarch64" ? 183 : 62, 18);
  return b;
}
// HTTP CONTRACT FIXTURE, not a fake SDK or a live NxDB service. All calls below
// execute the actual installed nxmirror-db package against real SQLite SQL.
async function fixture(t, credentials = env, options = {}) {
  const faults = options.faults ?? {};
  const records = new Map();
  const sql = new DatabaseSync(":memory:");
  const objects = new Map();
  let unavailable = false;
  const server = createServer(async (req, res) => {
    try {
      if (unavailable) {
        res.writeHead(503);
        res.end("{}");
        return;
      }
      if (credentials.NXDB_TOKEN) {
        assert.equal(
          req.headers.authorization,
          "Bearer " + credentials.NXDB_TOKEN,
        );
        assert.equal(req.headers["x-nxdb-password"], undefined);
      } else
        assert.equal(
          req.headers["x-nxdb-password"],
          credentials.NXMIRROR_APP_DB_PASSWORD,
        );
      const path = new URL(req.url, "http://fixture").pathname;
      const chunks = [];
      for await (const c of req) chunks.push(c);
      const body = chunks.length ? JSON.parse(Buffer.concat(chunks)) : {};
      let data = {};
      let responseDelay = 0;
      if (path === "/api/db/connect")
        data = {
          connected: true,
          database: { engine: "sqlite" },
          permissions: ["sql", "schema", "files"],
        };
      else if (path === "/api/db/query") {
        if (!body.params) {
          sql.exec(body.sql);
          data = { changes: 0 };
        } else {
          if (
            faults.unsafeCAS &&
            /^UPDATE mozhi_distribution_probes_v2 SET/.test(body.sql)
          )
            sql
              .prepare(
                "UPDATE mozhi_distribution_probes_v2 SET revision=0 WHERE id=?",
              )
              .run(body.params[1]);
          const statement = sql.prepare(body.sql);
          const rows = statement.columns().length
            ? statement.all(...body.params)
            : [];
          const result = statement.columns().length
            ? null
            : statement.run(...body.params);
          data = {
            rows,
            changes: result
              ? Number(result.changes)
              : Number(sql.prepare("SELECT changes() AS n").get().n),
          };
          if (faults.misreportedChanges) data.changes = 1;
          if (faults.queryFailures > 0 && /^SELECT/.test(body.sql)) {
            faults.queryFailures--;
            res.writeHead(503);
            res.end("{}");
            return;
          }
        }
      } else if (path === "/api/db/storage/upload") {
        const id = randomUUID();
        const b = Buffer.from(body.content, "base64");
        objects.set(id, b);
        records.set(id, {
          id,
          folder: body.folder,
          filename: body.filename,
          public: false,
        });
        if (faults.lostUploadResponse) {
          res.destroy();
          return;
        }
        responseDelay = faults.uploadDelayMs ?? 0;
        data = {
          file: {
            id,
            size: b.length,
            checksum: sha(b),
            public: faults.publicProbe === true,
          },
        };
      } else if (path.startsWith("/api/db/storage/download/")) {
        const b = objects.get(path.split("/").at(-1));
        if (!b) {
          res.writeHead(404);
          res.end("{}");
          return;
        }
        res.writeHead(200, { "content-type": "application/octet-stream" });
        res.end(faults.corruptDownload ? Buffer.alloc(b.length) : b);
        return;
      } else if (path === "/api/db/storage/delete") {
        if (faults.deleteFailures > 0) {
          faults.deleteFailures--;
          res.writeHead(503);
          res.end("{}");
          return;
        }
        if (!faults.ignoreDelete) {
          objects.delete(body.id);
          records.delete(body.id);
        }
        data = { deleted: true };
      } else if (path === "/api/db/storage/list") {
        const folder = new URL(req.url, "http://fixture").searchParams.get(
          "folder",
        );
        data = {
          files: [...records.values()].filter((file) => file.folder === folder),
        };
      } else throw Error("unexpected SDK endpoint " + path);
      res.setHeader("content-type", "application/json");
      if (
        path === "/api/db/query" &&
        /^SELECT 1 AS connected/.test(body.sql) &&
        faults.bodyDelayMs
      ) {
        res.writeHead(200);
        res.flushHeaders();
        await new Promise((resolve) => setTimeout(resolve, faults.bodyDelayMs));
      }
      if (responseDelay)
        await new Promise((resolve) => setTimeout(resolve, responseDelay));
      res.end(JSON.stringify(data));
    } catch (e) {
      res.writeHead(500);
      res.end(JSON.stringify({ error: e.message }));
    }
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  t.after(() => {
    server.closeAllConnections();
    server.close();
    sql.close();
  });
  const base = `http://127.0.0.1:${server.address().port}/api`;
  const logs = [];
  const connectOptions = [];
  const service = createService({
    env: credentials,
    connect: (opts) => {
      connectOptions.push(opts);
      return NxDB.connect({ ...opts, apiBase: base, retries: 0 });
    },
    logger: (e) => logs.push(e),
    ...options.service,
  });
  const request = async (path, method = "GET", body) =>
    service.handle(
      new Request("https://distribution.test" + path, {
        method,
        headers: {
          ...(Buffer.isBuffer(body)
            ? {
                "x-content-sha256": sha(body),
                "content-type": "application/octet-stream",
              }
            : { "content-type": "application/json" }),
        },
        body:
          body === undefined
            ? undefined
            : Buffer.isBuffer(body)
              ? body
              : JSON.stringify(body),
      }),
      { ip: "fixture-client" },
    );
  async function upload(
    v,
    arch,
    bytes = elf(arch),
    checksum = sha(bytes),
    options = {},
  ) {
    let response = await request("/api/releases/upload", "POST", {
      operation: options.archive ? "begin_archive" : "begin",
      version: v,
      architecture: arch,
      size: bytes.length,
      sha256: checksum,
      channel: "experimental",
      release_notes: "Test release only",
      license_notices:
        options.notices ?? "Test fixture only; never a published artifact",
      smoke_mode: "run",
    });
    if (response.status !== 201) return response;
    const u = await response.json();
    for (let part = 0; part < u.part_count; part++) {
      response = await request(
        `/api/releases/upload?upload_id=${u.upload_id}&part=${part}`,
        "POST",
        bytes.subarray(part * CHUNK_SIZE, (part + 1) * CHUNK_SIZE),
      );
      assert.equal(response.status, 200, await response.clone().text());
    }
    return request("/api/releases/upload", "POST", {
      operation: "complete",
      upload_id: u.upload_id,
    });
  }
  return {
    request,
    upload,
    objects,
    logs,
    sql,
    faults,
    records,
    sdkBase: base,
    connectOptions,
    setUnavailable: () => {
      unavailable = true;
    },
  };
}
test("configuration and ELF fail closed", () => {
  assert.throws(() => configuration({}));
  assert.equal(configuration(env).password, env.NXMIRROR_APP_DB_PASSWORD);
  for (const arch of ["linux-aarch64", "linux-x86_64"])
    validateELF(elf(arch), arch);
  assert.throws(() => validateELF(elf("linux-aarch64"), "linux-x86_64"));
  assert.throws(() => validateELF(Buffer.from("invalid"), "linux-x86_64"));
});
test("actual SDK contract: manual uploads, publish, immutable previous versions, streaming and rollback", async (t) => {
  const f = await fixture(t);
  assert.equal((await f.request("/api/health")).status, 200);
  assert.equal((await f.request("/api/releases/latest")).status, 404);
  for (const v of ["3.12.0", "3.13.0"]) {
    const bytes = elf("linux-x86_64", CHUNK_SIZE + 128);
    assert.equal((await f.upload(v, "linux-aarch64")).status, 200);
    assert.equal((await f.upload(v, "linux-x86_64", bytes)).status, 200);
    assert.equal((await f.request(`/${v}/linux-x86_64.bin`)).status, 404);
    assert.equal(
      (await f.request(`/api/releases/${v}/publish`, "POST", {})).status,
      200,
    );
    const metadata = await (await f.request("/api/releases/latest")).json();
    assert.equal(metadata.version, v);
    assert.equal(metadata.files["linux-x86_64"].sha256, sha(bytes));
    const download = await f.request(`/${v}/linux-x86_64.bin`);
    assert.equal(download.headers.get("content-length"), String(bytes.length));
    assert.deepEqual(Buffer.from(await download.arrayBuffer()), bytes);
    assert.equal((await f.request(`/api/releases/${v}`, "DELETE")).status, 409);
    assert.equal((await f.upload(v, "linux-aarch64")).status, 409);
  }
  assert.equal(
    (await f.request("/api/releases/3.12.0/rollback", "POST", {})).status,
    200,
  );
  assert.equal(
    (await (await f.request("/api/releases/latest")).json()).version,
    "3.12.0",
  );
  assert.equal((await f.request("/3.13.0/linux-aarch64.bin")).status, 200);
  assert.deepEqual(
    Buffer.from(
      await (await f.request("/latest/linux-aarch64.bin")).arrayBuffer(),
    ),
    elf("linux-aarch64"),
  );
  const publicText = JSON.stringify(
    await (await f.request("/api/releases")).json(),
  );
  for (const secret of [
    env.NXMIRROR_APP_DB_ID,
    env.NXMIRROR_APP_DB_PASSWORD,
    ...f.objects.keys(),
  ])
    assert.ok(!publicText.includes(secret));
  assert.ok(!JSON.stringify(f.logs).includes(env.NXMIRROR_APP_DB_PASSWORD));
});
test("keyless API still rejects wrong SHA, missing architecture and traversal", async (t) => {
  const f = await fixture(t);
  assert.equal(
    (await f.request("/api/releases/upload", "POST", {})).status,
    400,
  );
  assert.equal(
    (await f.upload("3.12.0", "linux-x86_64", elf("linux-aarch64"))).status,
    422,
  );
  assert.equal(
    (
      await f.upload(
        "3.12.0",
        "linux-aarch64",
        elf("linux-aarch64"),
        "0".repeat(64),
      )
    ).status,
    422,
  );
  assert.equal(
    (await f.request("/api/releases/3.12.0/publish", "POST", {})).status,
    409,
  );
  assert.equal((await f.request("/api/releases/3.12.0", "DELETE")).status, 200);
  assert.equal((await f.request("/api/releases/%2fetc%2fpasswd")).status, 400);
  assert.equal((await f.request("/99.0.0/linux-x86_64.bin")).status, 404);
  f.setUnavailable();
  const response = await f.request("/api/health");
  assert.equal(response.status, 503);
  assert.ok(!(await response.text()).includes("password"));
});
test("draft inspection and deletion are also keyless; default catalog stays published-only", async (t) => {
  const f = await fixture(t);
  assert.equal((await f.upload("3.12.0", "linux-x86_64")).status, 200);
  assert.deepEqual(await (await f.request("/api/releases")).json(), {
    releases: [],
  });
  assert.equal((await f.request("/api/releases/3.12.0")).status, 404);
  const review = await f.request("/api/releases/3.12.0?draft=1");
  assert.equal(review.status, 200);
  assert.equal((await review.json()).status, "draft");
  assert.equal((await f.request("/api/releases/3.12.0", "DELETE")).status, 200);
  assert.equal((await f.request("/api/releases/3.12.0?draft=1")).status, 404);
});

test("SDK connect suppression never produces a healthy unauthenticated backend", async () => {
  let probes = 0;
  const svc = createService({
    env,
    connect: async () => ({
      connectInfo: async () => {
        probes++;
        throw Error("secret provider error");
      },
    }),
    logger: () => {},
  });
  const r = await svc.handle(new Request("https://example.test/api/health"));
  assert.equal(probes, 1);
  assert.equal(r.status, 503);
  assert.ok(!(await r.text()).includes("secret provider error"));
});

test("16 MiB upload is private until explicit publish and concurrent publish has one winner", async (t) => {
  const f = await fixture(t);
  const bytes = elf("linux-x86_64", 16777216);
  assert.equal((await f.upload("4.0.0", "linux-x86_64", bytes)).status, 200);
  assert.equal((await f.upload("4.0.0", "linux-aarch64")).status, 200);
  const attempts = await Promise.all([
    f.request("/api/releases/4.0.0/publish", "POST", {}),
    f.request("/api/releases/4.0.0/publish", "POST", {}),
  ]);
  assert.deepEqual(attempts.map((r) => r.status).sort(), [200, 409]);
  const response = await f.request("/4.0.0/linux-x86_64.bin");
  assert.equal(response.headers.get("content-length"), "16777216");
  assert.equal(sha(Buffer.from(await response.arrayBuffer())), sha(bytes));
});

test("keyless Mozhi API retains official SDK NXDB_ID/NXDB_TOKEN authentication", async (t) => {
  const tokenEnv = {
    NXDB_ID: env.NXMIRROR_APP_DB_ID,
    NXDB_TOKEN: "fixture-scoped-database-token-not-a-real-secret",
  };
  const f = await fixture(t, tokenEnv);
  const response = await f.request("/api/health");
  assert.equal(response.status, 200);
  const text = await response.text();
  assert.ok(!text.includes(tokenEnv.NXDB_TOKEN));
  assert.ok(!text.includes(tokenEnv.NXDB_ID));
  assert.equal(configuration(tokenEnv).token, tokenEnv.NXDB_TOKEN);
});
test("readiness exposes only missing roles, never environment names or values", async () => {
  const service = createService({
    env: {},
    logger: () => {},
  });
  const r = await service.handle(
    new Request("https://example.test/api/health"),
  );
  assert.equal(r.status, 503);
  const result = await r.json();
  assert.deepEqual(result.missing_configuration, [
    "database_identity",
    "database_authentication",
  ]);
});

test("CAS uses statement RETURNING proof even when provider changes counters lie; no concurrent catalog update is lost", async (t) => {
  const f = await fixture(t, env, {
    faults: { misreportedChanges: true },
    service: { safetyOptions: { backoffMs: 1 } },
  });
  assert.equal((await f.request("/api/health")).status, 200);
  const proof = f.logs.find((e) => e.event === "nxdb_concurrent_cas_result");
  assert.equal(proof.workers, 8);
  assert.equal(proof.returning_winners, 1);
  assert.deepEqual(proof.reported_changes, Array(8).fill(1));
  assert.equal(proof.persisted_revision, 1);
  assert.equal(proof.owner_matches, true);
  const results = await Promise.all(
    Array.from({ length: 6 }, (_, i) => f.upload(`8.0.${i}`, "linux-x86_64")),
  );
  assert.deepEqual(
    results.map((r) => r.status),
    Array(6).fill(200),
  );
  const catalog = JSON.parse(
    f.sql
      .prepare("SELECT data FROM mozhi_distribution_catalog WHERE id=1")
      .get().data,
  );
  assert.equal(Object.keys(catalog.releases).length, 6);
  for (let i = 0; i < 6; i++)
    assert.ok(catalog.releases[`8.0.${i}`].files["linux-x86_64"]);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
});

test("eight independent SDK worker threads competing on one revision have exactly one persisted winner", async (t) => {
  const { Worker } = await import("node:worker_threads");
  const { once } = await import("node:events");
  const f = await fixture(t, env, { faults: { misreportedChanges: true } });
  assert.equal((await f.request("/api/health")).status, 200);
  const id = randomUUID();
  f.sql
    .prepare("INSERT INTO mozhi_distribution_probes_v2 VALUES(?,0,'',?)")
    .run(id, Date.now());
  const owners = Array.from({ length: 8 }, () => randomUUID());
  const workers = owners.map(
    (owner) =>
      new Worker(new URL("./fixtures/cas-worker.mjs", import.meta.url), {
        workerData: {
          id,
          owner,
          apiBase: f.sdkBase,
          databaseId: env.NXMIRROR_APP_DB_ID,
          password: env.NXMIRROR_APP_DB_PASSWORD,
        },
      }),
  );
  t.after(() => Promise.all(workers.map((w) => w.terminate())));
  await Promise.all(
    workers.map(async (w) =>
      assert.equal((await once(w, "message"))[0], "ready"),
    ),
  );
  const replies = workers.map((w) => once(w, "message"));
  workers.forEach((w) => w.postMessage("go"));
  const results = (await Promise.all(replies)).map(([value]) => value);
  assert.equal(results.filter((r) => r.rows.length === 1).length, 1);
  const winner = results.find((r) => r.rows.length === 1).rows[0];
  const row = f.sql
    .prepare("SELECT * FROM mozhi_distribution_probes_v2 WHERE id=?")
    .get(id);
  assert.equal(row.revision, 1);
  assert.equal(row.owner, winner.owner);
  assert.ok(owners.includes(row.owner));
  f.sql.prepare("DELETE FROM mozhi_distribution_probes_v2 WHERE id=?").run(id);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
});

test("non-atomic provider simulation fails health/writes closed, cleans probes and retains published reads; recovery re-probes", async (t) => {
  const f = await fixture(t, env, {
    faults: {},
    service: { readinessTtlMs: 0 },
  });
  assert.equal((await f.upload("3.12.0", "linux-x86_64")).status, 200);
  assert.equal((await f.upload("3.12.0", "linux-aarch64")).status, 200);
  assert.equal(
    (await f.request("/api/releases/3.12.0/publish", "POST", {})).status,
    200,
  );
  f.faults.unsafeCAS = true;
  const bad = await f.request("/api/health");
  assert.equal(bad.status, 503);
  const error = await bad.json();
  assert.equal(error.error, "nxdb_concurrent_cas_probe_failed");
  assert.ok(
    f.logs.some(
      (e) =>
        e.request_id === error.request_id &&
        e.event === "nxdb_concurrent_cas_result" &&
        e.returning_winners === 8,
    ),
  );
  assert.equal((await f.request("/api/releases/latest")).status, 200);
  const bytes = await f.request("/3.12.0/linux-x86_64.bin");
  assert.equal(bytes.status, 200);
  assert.equal(
    sha(Buffer.from(await bytes.arrayBuffer())),
    sha(elf("linux-x86_64")),
  );
  assert.equal(
    (await f.request("/api/releases/3.12.0/rollback", "POST", {})).status,
    503,
  );
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
  assert.equal(f.objects.size, 2); // Release objects only; all probe objects removed.
  f.faults.unsafeCAS = false;
  assert.equal((await f.request("/api/health")).status, 200);
  for (const secret of [env.NXMIRROR_APP_DB_ID, env.NXMIRROR_APP_DB_PASSWORD])
    assert.ok(!JSON.stringify(f.logs).includes(secret));
});

test("public/corrupt probe objects are cleaned before failure, never reported healthy", async (t) => {
  for (const fault of ["publicProbe", "corruptDownload"]) {
    const f = await fixture(t, env, { faults: { [fault]: true } });
    assert.equal((await f.request("/api/health")).status, 503);
    assert.equal(f.objects.size, 0);
    assert.equal(
      f.sql
        .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
        .get().n,
      0,
    );
    f.faults[fault] = false;
    assert.equal((await f.request("/api/health")).status, 200);
  }
});

test("delete acknowledgement alone is not cleanup: retain durable intent and recover after deletion works", async (t) => {
  const f = await fixture(t, env, { faults: { ignoreDelete: true } });
  const response = await f.request("/api/health");
  assert.equal(response.status, 503);
  assert.equal(
    (await response.json()).error,
    "nxdb_storage_probe_cleanup_failed",
  );
  assert.equal(f.objects.size, 1);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    1,
  );
  f.faults.ignoreDelete = false;
  assert.equal((await f.request("/api/health")).status, 200);
  assert.equal(f.objects.size, 0);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
});

test("timed-out upload is not retried, quarantines readiness, then late completion is cleaned before recovery", async (t) => {
  const f = await fixture(t, env, {
    faults: { uploadDelayMs: 350 },
    service: { safetyOptions: { operationMs: 100, backoffMs: 1 } },
  });
  const response = await f.request("/api/health");
  assert.equal(response.status, 503);
  assert.equal(f.objects.size, 1);
  const pending = await f.request("/api/health");
  assert.equal(pending.status, 503);
  assert.equal((await pending.json()).error, "nxdb_operation_pending");
  f.faults.uploadDelayMs = 0;
  await new Promise((resolve) => setTimeout(resolve, 400));
  assert.equal((await f.request("/api/health")).status, 200);
  assert.equal(f.objects.size, 0);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
  assert.equal(
    f.logs.filter(
      (e) =>
        e.event === "nxdb_operation_failed" && e.stage === "storage_upload",
    ).length,
    1,
  );
});

test("bounded transient read retries recover but do not expose provider errors or credentials", async (t) => {
  const f = await fixture(t, env, {
    faults: { queryFailures: 2 },
    service: { safetyOptions: { backoffMs: 1 } },
  });
  assert.equal((await f.request("/api/health")).status, 200);
  assert.equal(
    f.logs.filter(
      (e) => e.event === "nxdb_operation_failed" && e.stage === "sql_query",
    ).length,
    2,
  );
  const failed = await fixture(t, env, {
    faults: { queryFailures: 10 },
    service: { safetyOptions: { backoffMs: 1 } },
  });
  assert.equal((await failed.request("/api/health")).status, 503);
  assert.equal(
    failed.logs.filter(
      (e) => e.event === "nxdb_operation_failed" && e.stage === "sql_query",
    ).length,
    3,
  );
  failed.faults.queryFailures = 0;
  assert.equal((await failed.request("/api/health")).status, 200);
});

test("stale probe recovery deletes only UUID-owned exact probe folders, never release storage", async (t) => {
  const f = await fixture(t, env, { service: { readinessTtlMs: 0 } });
  assert.equal((await f.request("/api/health")).status, 200);
  const id = randomUUID();
  const object = randomUUID();
  const unrelated = randomUUID();
  f.sql
    .prepare("INSERT INTO mozhi_distribution_probes_v2 VALUES(?,0,'',?)")
    .run(id, Date.now() - 700000);
  f.objects.set(object, Buffer.from("orphan probe"));
  f.records.set(object, {
    id: object,
    folder: `mozhi-distribution-system/probes-v2/${id}`,
    filename: "capability.bin",
    public: false,
  });
  f.objects.set(unrelated, Buffer.from("release retained"));
  f.records.set(unrelated, {
    id: unrelated,
    folder: "releases/3.12.0",
    filename: "linux-x86_64.bin",
    public: false,
  });
  assert.equal((await f.request("/api/health")).status, 200);
  assert.ok(!f.objects.has(object));
  assert.ok(f.objects.has(unrelated));
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
});

test("conflicting environment database IDs fail closed without revealing either ID", async () => {
  assert.throws(
    () => configuration({ ...env, NXDB_ID: "other-private-identity" }),
    { code: "nxdb_database_identity_conflict" },
  );
  const service = createService({
    env: { ...env, NXDB_ID: "other-private-identity" },
    logger: () => {},
  });
  const response = await service.handle(
    new Request("https://example.test/api/health"),
  );
  assert.equal(response.status, 503);
  const text = await response.text();
  assert.ok(!text.includes("other-private-identity"));
  assert.ok(!text.includes(env.NXMIRROR_APP_DB_ID));
});

test("health forces fresh critical checks even on a warm successful instance", async (t) => {
  const f = await fixture(t);
  const good = await f.request("/api/health");
  assert.equal(good.status, 200);
  const id = good.headers.get("x-request-id");
  assert.match(id, /^[a-f0-9-]{36}$/);
  assert.ok(
    f.logs.some(
      (e) =>
        e.request_id === id &&
        e.event === "nxdb_readiness_verified" &&
        e.cleanup_verified,
    ),
  );
  assert.equal(f.connectOptions[0].retries, 0);
  f.faults.unsafeCAS = true;
  assert.equal((await f.request("/api/health")).status, 503);
});

test("deadline includes SDK response body, retries only bounded read operations, and recovers", async (t) => {
  const f = await fixture(t, env, {
    faults: { bodyDelayMs: 250 },
    service: { safetyOptions: { operationMs: 80, backoffMs: 1 } },
  });
  const started = Date.now();
  const response = await f.request("/api/health");
  assert.equal(response.status, 503);
  assert.equal((await response.json()).error, "nxdb_operation_timeout");
  assert.ok(Date.now() - started < 1500);
  assert.equal(f.objects.size, 0);
  const timedOut = f.logs.filter(
    (e) => e.stage === "sql_query" && e.code === "nxdb_operation_timeout",
  );
  assert.equal(timedOut.length, 3);
  f.faults.bodyDelayMs = 0;
  assert.equal((await f.request("/api/health")).status, 200);
});

test("lost upload response retains its intent during ambiguity window instead of racing remote completion", async (t) => {
  const f = await fixture(t, env, {
    faults: { lostUploadResponse: true },
    service: { safetyOptions: { uncertaintyMs: 300, backoffMs: 1 } },
  });
  assert.equal((await f.request("/api/health")).status, 503);
  assert.equal(f.objects.size, 1);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    1,
  );
  f.faults.lostUploadResponse = false;
  assert.equal((await f.request("/api/health")).status, 503);
  await new Promise((resolve) => setTimeout(resolve, 350));
  assert.equal((await f.request("/api/health")).status, 200);
  assert.equal(f.objects.size, 0);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
});

test("idempotent delete retries can establish verified cleanup without an unjustified quarantine", async (t) => {
  const f = await fixture(t, env, {
    faults: { deleteFailures: 2 },
    service: { safetyOptions: { backoffMs: 1 } },
  });
  assert.equal((await f.request("/api/health")).status, 200);
  assert.equal(f.objects.size, 0);
  assert.equal(
    f.sql
      .prepare("SELECT COUNT(*) AS n FROM mozhi_distribution_probes_v2")
      .get().n,
    0,
  );
  assert.equal(
    f.logs.filter(
      (e) =>
        e.stage === "storage_delete" && e.event === "nxdb_operation_failed",
    ).length,
    2,
  );
});

test("NxDB tar.gz archives remain private until publish, stream exact pinned bytes and expose executable identity", async (t) => {
  const f = await fixture(t);
  const pins = JSON.parse(
    await readFile(
      new URL("../../installer/website-release.json", import.meta.url),
    ),
  );
  for (const arch of ["linux-x86_64", "linux-aarch64"]) {
    const bytes = await readFile(
      new URL(`../public/install/mozhi-3.12.0-${arch}.tar.gz`, import.meta.url),
    );
    const inspected = inspectArchive(bytes, arch, "3.12.0");
    const response = await f.upload("3.12.0", arch, bytes, sha(bytes), {
      archive: true,
      notices: inspected.notices,
    });
    assert.equal(response.status, 200, await response.clone().text());
    assert.equal((await f.request(`/3.12.0/${arch}.tar.gz`)).status, 404);
    const meta = await response.json();
    assert.equal(meta.files[arch].format, "tar.gz");
    assert.deepEqual(meta.files[arch].executable, inspected.executable);
  }
  assert.equal(
    (await f.request("/api/releases/3.12.0/publish", "POST", {})).status,
    200,
  );
  const latest = await (await f.request("/api/releases/latest")).json();
  assert.deepEqual(latest.filenames.sort(), [
    "linux-aarch64.tar.gz",
    "linux-x86_64.tar.gz",
  ]);
  for (const arch of latest.architectures) {
    const r = await f.request(`/latest/${arch}.tar.gz`);
    assert.equal(r.status, 200);
    assert.equal(r.headers.get("content-type"), "application/gzip");
    assert.equal(
      sha(Buffer.from(await r.arrayBuffer())),
      pins.targets[arch].sha256,
    );
    assert.equal(latest.files[arch].sha256, pins.targets[arch].sha256);
    assert.equal((await f.request(`/3.12.0/${arch}.bin`)).status, 404);
    assert.equal((await f.upload("3.12.0", arch)).status, 409);
  }
});

test("published legacy archives can only be attached with identical executable and notices; old binary stays byte-identical", async (t) => {
  const f = await fixture(t);
  const arch = "linux-x86_64";
  const bytes = await readFile(
    new URL(`../public/install/mozhi-3.12.0-${arch}.tar.gz`, import.meta.url),
  );
  const inspected = inspectArchive(bytes, arch, "3.12.0");
  // Derive the unchanged executable using the same trusted native fixture tar,
  // never execute the supplied archive while validating a release upload.
  const { execFileSync } = await import("node:child_process");
  for (const target of ["linux-x86_64", "linux-aarch64"]) {
    const path = new URL(
      `../public/install/mozhi-3.12.0-${target}.tar.gz`,
      import.meta.url,
    );
    const binary = execFileSync(
      "tar",
      ["-xOzf", path.pathname, `mozhi/${target}/bin/mz`],
      { maxBuffer: 16777216 },
    );
    assert.equal(
      (
        await f.upload("3.12.0", target, binary, sha(binary), {
          notices: inspected.notices,
        })
      ).status,
      200,
    );
  }
  assert.equal(
    (await f.request("/api/releases/3.12.0/publish", "POST", {})).status,
    200,
  );
  const before = await (await f.request("/api/releases/latest")).json();
  const original = Buffer.from(
    await (await f.request(`/3.12.0/${arch}.bin`)).arrayBuffer(),
  );
  assert.equal(
    (
      await f.upload("3.12.0", arch, bytes, sha(bytes), {
        archive: true,
        notices: inspected.notices,
      })
    ).status,
    200,
  );
  const after = await (await f.request("/api/releases/latest")).json();
  assert.equal(before.publication_timestamp, after.publication_timestamp);
  assert.equal(after.files[arch].format, "tar.gz");
  assert.equal(after.files[arch].executable.sha256, sha(original));
  assert.deepEqual(
    Buffer.from(await (await f.request(`/3.12.0/${arch}.bin`)).arrayBuffer()),
    original,
  );
  assert.equal(
    (
      await f.upload("3.12.0", arch, bytes, sha(bytes), {
        archive: true,
        notices: inspected.notices,
      })
    ).status,
    409,
  );
  // A different already-published ELF is never replaced by this archive.
  const other = await fixture(t);
  for (const a of ["linux-x86_64", "linux-aarch64"])
    assert.equal(
      (
        await other.upload("3.12.0", a, elf(a), undefined, {
          notices: inspected.notices,
        })
      ).status,
      200,
    );
  assert.equal(
    (await other.request("/api/releases/3.12.0/publish", "POST", {})).status,
    200,
  );
  assert.equal(
    (
      await other.upload("3.12.0", arch, bytes, sha(bytes), {
        archive: true,
        notices: inspected.notices,
      })
    ).status,
    422,
  );
});

test("archive upload fails closed on wrong CPU, version, gzip content or complete license notice mismatch", async (t) => {
  const bytes = await readFile(
    new URL(
      "../public/install/mozhi-3.12.0-linux-x86_64.tar.gz",
      import.meta.url,
    ),
  );
  const notices = inspectArchive(bytes, "linux-x86_64", "3.12.0").notices;
  for (const [v, a, b, n] of [
    ["3.12.0", "linux-aarch64", bytes, notices],
    ["3.99.0", "linux-x86_64", bytes, notices],
    ["3.12.0", "linux-x86_64", elf("linux-x86_64"), notices],
    ["3.12.0", "linux-x86_64", bytes, "Incomplete notices"],
  ]) {
    const f = await fixture(t);
    assert.equal(
      (await f.upload(v, a, b, sha(b), { archive: true, notices: n })).status,
      422,
    );
    assert.equal((await f.request(`/${v}/${a}.tar.gz`)).status, 404);
    assert.equal((await f.request("/api/releases/latest")).status, 404);
  }
});

test("only preview failures expose bounded capability counters, never probe IDs/owners/credentials; production logs stay server-only", async (t) => {
  for (const preview of [true, false]) {
    const f = await fixture(
      t,
      { ...env, CONTEXT: preview ? "deploy-preview" : "production" },
      { faults: { unsafeCAS: true } },
    );
    const r = await f.request("/api/health");
    assert.equal(r.status, 503);
    const header = r.headers.get("x-mozhi-preview-probe-trace");
    assert.equal(!!header, preview);
    if (preview) {
      const trace = Buffer.from(header, "base64url").toString("utf8");
      assert.ok(trace.includes("returning_winners"));
      assert.ok(!trace.includes(env.NXMIRROR_APP_DB_PASSWORD));
      assert.ok(!trace.includes(env.NXMIRROR_APP_DB_ID));
      assert.doesNotMatch(
        trace,
        /[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}/,
      );
    }
  }
});
