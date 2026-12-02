import assert from "node:assert/strict";
import { createServer } from "node:http";
import { DatabaseSync } from "node:sqlite";
import { randomUUID, createHash } from "node:crypto";
import NxDB from "nxmirror-db";
import { createService, CHUNK_SIZE } from "../distribution.mjs";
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
export async function fixture(t, credentials = env, options = {}) {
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
  const request = async (path, method = "GET", body, extraHeaders = {}) =>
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
          ...extraHeaders,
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
