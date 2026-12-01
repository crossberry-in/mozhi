import test from "node:test";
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
  mz_API_KEY: "fixture-upload-key-not-a-real-secret-123456789",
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
async function fixture(t, credentials = env) {
  const sql = new DatabaseSync(":memory:");
  const objects = new Map();
  let unavailable = false;
  const server = createServer(async (req, res) => {
    try {
      // Mozhi API authorization must never be forwarded to the NxDB SDK.
      assert.ok(!JSON.stringify(req.headers).includes(credentials.mz_API_KEY));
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
        }
      } else if (path === "/api/db/storage/upload") {
        const id = randomUUID();
        const b = Buffer.from(body.content, "base64");
        objects.set(id, b);
        data = {
          file: { id, size: b.length, checksum: sha(b), public: false },
        };
      } else if (path.startsWith("/api/db/storage/download/")) {
        const b = objects.get(path.split("/").at(-1));
        if (!b) {
          res.writeHead(404);
          res.end("{}");
          return;
        }
        res.writeHead(200, { "content-type": "application/octet-stream" });
        res.end(b);
        return;
      } else if (path === "/api/db/storage/delete") {
        objects.delete(body.id);
        data = { deleted: true };
      } else throw Error("unexpected SDK endpoint " + path);
      res.setHeader("content-type", "application/json");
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
  const service = createService({
    env: credentials,
    connect: (opts) => NxDB.connect({ ...opts, apiBase: base, retries: 0 }),
    logger: (e) => logs.push(e),
  });
  const request = async (path, method = "GET", body, auth = true) =>
    service.handle(
      new Request("https://distribution.test" + path, {
        method,
        headers: {
          ...(auth ? { authorization: "Bearer " + env.mz_API_KEY } : {}),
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
  async function upload(v, arch, bytes = elf(arch), checksum = sha(bytes)) {
    let response = await request("/api/releases/upload", "POST", {
      operation: "begin",
      version: v,
      architecture: arch,
      size: bytes.length,
      sha256: checksum,
      channel: "experimental",
      release_notes: "Test release only",
      license_notices: "Test fixture only; never a published artifact",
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
    setUnavailable: () => {
      unavailable = true;
    },
  };
}
test("configuration and ELF fail closed", () => {
  assert.throws(() => configuration({}));
  assert.throws(() => configuration({ ...env, mz_API_KEY: undefined }));
  assert.throws(() => configuration({ ...env, mz_API_KEY: "mzkey" }));
  assert.equal(configuration(env).key, env.mz_API_KEY);
  assert.throws(() =>
    configuration({ ...env, mz_API_KEY: env.NXMIRROR_APP_DB_PASSWORD }),
  );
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
    env.mz_API_KEY,
    ...f.objects.keys(),
  ])
    assert.ok(!publicText.includes(secret));
  assert.ok(!JSON.stringify(f.logs).includes(env.NXMIRROR_APP_DB_PASSWORD));
});
test("bad authentication, wrong SHA, missing architecture and traversal are rejected", async (t) => {
  const f = await fixture(t);
  assert.equal(
    (await f.request("/api/releases/upload", "POST", {}, false)).status,
    401,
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

test("official NXDB_ID/NXDB_TOKEN form uses actual SDK token headers and separate upload authentication", async (t) => {
  const tokenEnv = {
    NXDB_ID: env.NXMIRROR_APP_DB_ID,
    NXDB_TOKEN: "fixture-scoped-database-token-not-a-real-secret",
    mz_API_KEY: env.mz_API_KEY,
  };
  const f = await fixture(t, tokenEnv);
  const response = await f.request("/api/health");
  assert.equal(response.status, 200);
  const text = await response.text();
  assert.ok(!text.includes(tokenEnv.NXDB_TOKEN));
  assert.ok(!text.includes(tokenEnv.NXDB_ID));
  assert.throws(() =>
    configuration({ ...tokenEnv, mz_API_KEY: tokenEnv.NXDB_TOKEN }),
  );
});
test("readiness exposes only missing roles, never environment names or values", async () => {
  const service = createService({
    env: { mz_API_KEY: env.mz_API_KEY },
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
  assert.ok(!JSON.stringify(result).includes(env.mz_API_KEY));
});
