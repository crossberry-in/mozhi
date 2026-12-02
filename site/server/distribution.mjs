// Server-only distribution service. Never import this module from app/components.
import { createAptService, APT_SCHEMA } from "./apt-service.mjs";
import NxDB, { SDK_VERSION } from "nxmirror-db";
import { createHash, randomUUID } from "node:crypto";
import { inspectArchive } from "./release-archive.mjs";
import { AsyncLocalStorage } from "node:async_hooks";
import {
  Failure,
  createGuard,
  createProbes,
  PROBE_SCHEMA,
  returned,
} from "./nxdb-safety.mjs";

export const CHUNK_SIZE = 1024 * 1024;
const ARCHES = ["linux-aarch64", "linux-x86_64"];
const digest = (b) => createHash("sha256").update(b).digest("hex");
const VERSION = /^(0|[1-9]\d{0,5})\.(0|[1-9]\d{0,5})\.(0|[1-9]\d{0,5})$/;
const SHA = /^[a-f0-9]{64}$/;
const fail = (status, code) => {
  throw new Failure(status, code);
};
function version(v) {
  if (typeof v !== "string" || !VERSION.test(v)) fail(400, "invalid_version");
  return v;
}
function architecture(a) {
  if (!ARCHES.includes(a)) fail(400, "invalid_architecture");
  return a;
}
export function validateELF(b, arch) {
  architecture(arch);
  if (
    b.length < 64 ||
    !b.subarray(0, 7).equals(Buffer.from([127, 69, 76, 70, 2, 1, 1])) ||
    ![2, 3].includes(b.readUInt16LE(16)) ||
    b.readUInt16LE(18) !== (arch === "linux-aarch64" ? 183 : 62)
  )
    fail(422, "invalid_elf_architecture");
}
function configured(value) {
  return typeof value === "string" && value.trim().length > 0;
}
function missingConfiguration(env) {
  return [
    !configured(env.NXMIRROR_APP_DB_ID) && !configured(env.NXDB_ID)
      ? "database_identity"
      : null,
    !configured(env.NXMIRROR_APP_DB_PASSWORD) && !configured(env.NXDB_TOKEN)
      ? "database_authentication"
      : null,
  ].filter(Boolean);
}
export function configuration(env = process.env) {
  if (missingConfiguration(env).length) fail(503, "backend_not_configured");
  if (
    configured(env.NXMIRROR_APP_DB_ID) &&
    configured(env.NXDB_ID) &&
    env.NXMIRROR_APP_DB_ID !== env.NXDB_ID
  )
    fail(503, "nxdb_database_identity_conflict");
  const databaseId = configured(env.NXMIRROR_APP_DB_ID)
    ? env.NXMIRROR_APP_DB_ID
    : env.NXDB_ID;
  const password = configured(env.NXMIRROR_APP_DB_PASSWORD)
    ? env.NXMIRROR_APP_DB_PASSWORD
    : undefined;
  const token = password ? undefined : env.NXDB_TOKEN;
  const max = Number(env.MAX_UPLOAD_SIZE ?? 16777216);
  if (!Number.isSafeInteger(max) || max < 64 || max > 16777216)
    fail(503, "invalid_upload_configuration");
  return { databaseId, password, token, max };
}
const headers = {
  "Content-Type": "application/json; charset=utf-8",
  "Cache-Control": "no-store",
  "X-Content-Type-Options": "nosniff",
};
const json = (body, status = 200, extra = {}) =>
  new Response(JSON.stringify(body), {
    status,
    headers: { ...headers, ...extra },
  });
async function readBody(req, max) {
  const len = req.headers.get("content-length");
  if (len !== null && (!/^\d+$/.test(len) || Number(len) > max))
    fail(413, "request_too_large");
  if (!req.body) return Buffer.alloc(0);
  const reader = req.body.getReader();
  let size = 0;
  const pieces = [];
  try {
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      size += value.byteLength;
      if (size > max) fail(413, "request_too_large");
      pieces.push(Buffer.from(value));
    }
  } catch (e) {
    await reader.cancel().catch(() => {});
    throw e;
  } finally {
    reader.releaseLock();
  }
  return Buffer.concat(pieces, size);
}
async function readJSON(req) {
  try {
    return JSON.parse((await readBody(req, 98304)).toString("utf8"));
  } catch (e) {
    if (e instanceof Failure) throw e;
    fail(400, "invalid_json");
  }
}
function external(r) {
  return {
    version: r.version,
    release_date: r.release_date,
    status: r.status,
    channel: r.channel,
    release_notes: r.notes,
    license_notices: r.notices,
    publication_timestamp: r.published_at ?? null,
    architectures: Object.keys({ ...r.files, ...r.archives }),
    filenames: Object.values({ ...r.files, ...r.archives }).map(
      (f) => f.filename,
    ),
    files: Object.fromEntries(
      Object.entries({ ...r.files, ...r.archives }).map(([a, f]) => [
        a,
        {
          filename: f.filename,
          sha256: f.sha256,
          size: f.size,
          url: `/${r.version}/${a}.${f.format === "tar.gz" ? "tar.gz" : "bin"}`,
          ...(f.format === "tar.gz"
            ? { format: "tar.gz", executable: f.executable }
            : {}),
        },
      ]),
    ),
    runtime: { smoke_mode: r.smoke_mode, glibc_min: r.glibc_min },
  };
}
const schema = `CREATE TABLE IF NOT EXISTS mozhi_distribution_catalog(id INTEGER PRIMARY KEY CHECK(id=1), revision INTEGER NOT NULL, data TEXT NOT NULL);
INSERT OR IGNORE INTO mozhi_distribution_catalog VALUES(1,0,'{"latest":null,"releases":{},"audit":[]}');
CREATE TABLE IF NOT EXISTS mozhi_distribution_uploads(id TEXT PRIMARY KEY, version TEXT NOT NULL, arch TEXT NOT NULL, bytes INTEGER NOT NULL, digest TEXT NOT NULL, state TEXT NOT NULL, created INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS mozhi_distribution_archive_uploads(id TEXT PRIMARY KEY);
CREATE TABLE IF NOT EXISTS mozhi_distribution_parts(upload_id TEXT NOT NULL, part INTEGER NOT NULL, object_id TEXT NOT NULL, digest TEXT NOT NULL, bytes INTEGER NOT NULL, PRIMARY KEY(upload_id,part));
CREATE TABLE IF NOT EXISTS mozhi_distribution_probes(id TEXT PRIMARY KEY, revision INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS mozhi_distribution_limits(key TEXT PRIMARY KEY,hits INTEGER NOT NULL,expires INTEGER NOT NULL);`;
export function createService({
  env = process.env,
  connect = NxDB.connect,
  logger = (entry) => console.log(JSON.stringify(entry)),
  safetyOptions = {},
  probeOptions = {},
  readinessTtlMs = 30000,
} = {}) {
  const context = new AsyncLocalStorage();
  const log = (entry) => {
    const ctx = context.getStore();
    // Deploy-preview diagnostics contain only fixed-shape capability-probe
    // counters/booleans, never provider data, identities, paths or credentials.
    if (
      ctx?.previewDiagnostics &&
      [
        "nxdb_cas_statement_invalid",
        "nxdb_concurrent_cas_result",
        "nxdb_probe_cleanup_failed",
        "nxdb_operation_failed",
      ].includes(entry.event)
    ) {
      ctx.probeTrace ??= [];
      if (ctx.probeTrace.length < 8) {
        const safe = { event: entry.event };
        for (const key of [
          "stage",
          "code",
          "attempt",
          "provider_status",
          "worker_index",
          "returned_rows",
          "truncated",
          "id_matches",
          "owner_matches",
          "revision_type",
          "revision_one",
          "reported_changes",
          "workers",
          "returning_winners",
          "persisted_rows",
          "persisted_revision",
        ])
          if (entry[key] !== undefined) safe[key] = entry[key];
        ctx.probeTrace.push(safe);
      }
    }
    logger({ request_id: ctx?.requestId ?? "startup", ...entry });
  };
  const guard = createGuard({ log, ...safetyOptions });
  const probes = createProbes({ guard, log, ...probeOptions });
  const apt = createAptService({
    env,
    dbReady,
    guard,
    log,
    getRelease: async (db, v) => (await catalog(db)).state.releases[v],
  });
  let connection;
  let readiness;
  let readyUntil = 0;
  async function connected() {
    const cfg = configuration(env);
    if (!connection) {
      const attempt = guard.scope(
        "connection",
        Date.now() + 12000,
        async () => {
          log({
            event: "nxdb_configuration",
            namespace: "mozhi_distribution_v1",
            environment:
              env.CONTEXT === "production"
                ? "production"
                : env.CONTEXT === "deploy-preview"
                  ? "deploy_preview"
                  : "other",
            identity_source: configured(env.NXMIRROR_APP_DB_ID)
              ? "original"
              : "sdk_alias",
            authentication_source: cfg.password ? "password" : "token",
            identity_aliases_present:
              configured(env.NXMIRROR_APP_DB_ID) && configured(env.NXDB_ID),
            identity_aliases_match:
              !configured(env.NXMIRROR_APP_DB_ID) ||
              !configured(env.NXDB_ID) ||
              env.NXMIRROR_APP_DB_ID === env.NXDB_ID,
          });
          const raw = await guard.call(
            "sdk_connect",
            () =>
              connect({
                databaseId: cfg.databaseId,
                ...(cfg.password
                  ? { password: cfg.password }
                  : { token: cfg.token }),
                timeoutMs: 8000,
                retries: 0,
              }),
            { retry: true },
          );
          const db = guard.wrap(raw);
          // connect() suppresses errors: construction is never evidence of auth.
          const info = await db.connectInfo();
          if (info.connected !== true || info.database?.engine !== "sqlite")
            fail(503, "nxdb_sqlite_unavailable");
          if (
            typeof info.database?.id === "string" &&
            info.database.id !== cfg.databaseId
          )
            fail(503, "nxdb_database_identity_mismatch");
          await db.query("SELECT 1 AS connected");
          await db.exec(schema + "\n" + PROBE_SCHEMA + "\n" + APT_SCHEMA);
          return db;
        },
      );
      connection = attempt;
      // Failed promises are evicted without a failed older attempt resetting a
      // newer connection. Warm invocations can recover after a transient outage.
      attempt.catch(() => {
        if (connection === attempt) connection = undefined;
      });
    }
    return connection;
  }
  async function dbReady(critical, force = false) {
    const db = await connected();
    // Published read-only metadata/downloads remain available during a probe
    // outage; health and every mutation still fail closed on critical checks.
    if (!critical) return db;
    if (guard.hasPending()) fail(503, "nxdb_operation_pending");
    if (force || Date.now() >= readyUntil) {
      if (!readiness) {
        const attempt = probes.run(db).then(() => {
          readyUntil = Date.now() + readinessTtlMs;
        });
        readiness = attempt;
        attempt.then(
          () => {
            if (readiness === attempt) readiness = undefined;
          },
          () => {
            readyUntil = 0;
            if (readiness === attempt) readiness = undefined;
          },
        );
      }
      await readiness;
    }
    return db;
  }
  async function catalog(db) {
    const result = await db.query(
      "SELECT revision,data FROM mozhi_distribution_catalog WHERE id=1",
    );
    if (result.rows.length !== 1) fail(503, "catalog_unavailable");
    const row = result.rows[0];
    if (
      !Number.isSafeInteger(Number(row.revision)) ||
      Number(row.revision) < 0 ||
      Number(row.revision) >= Number.MAX_SAFE_INTEGER
    )
      fail(503, "catalog_revision_invalid");
    return { revision: Number(row.revision), state: JSON.parse(row.data) };
  }
  async function change(db, event, mutate) {
    return guard.scope(randomUUID(), Date.now() + 25000, async () => {
      for (let attempt = 0; attempt < 8; attempt++) {
        const { revision, state } = await catalog(db);
        const result = mutate(state);
        state.audit.push({
          id: randomUUID(),
          at: new Date().toISOString(),
          ...event,
        });
        state.audit = state.audit.slice(-200);
        const encoded = JSON.stringify(state);
        if (Buffer.byteLength(encoded) > 524288)
          fail(507, "catalog_capacity_reached");
        const update = await db.query(
          "UPDATE mozhi_distribution_catalog SET revision=revision+1,data=? WHERE id=1 AND revision=? RETURNING revision,data",
          [encoded, revision],
        );
        if (
          returned(
            update,
            { revision: Number(revision) + 1, data: encoded },
            "nxdb_catalog_cas_result_invalid",
          )
        ) {
          log({ event: "distribution_mutation", ...event });
          return result;
        }
        await guard.backoff(attempt);
      }
      fail(409, "concurrent_change_retry");
    });
  }
  async function rate(db, ip) {
    const minute = Math.floor(Date.now() / 60000);
    const key = digest(String(ip ?? "unknown") + ":" + minute);
    const r = await db.query(
      "INSERT INTO mozhi_distribution_limits(key,hits,expires) VALUES(?,1,?) ON CONFLICT(key) DO UPDATE SET hits=hits+1 RETURNING hits",
      [key, Date.now() + 120000],
    );
    if (Number(r.rows[0]?.hits ?? 999) > 120) fail(429, "rate_limited");
    await db.query("DELETE FROM mozhi_distribution_limits WHERE expires<?", [
      Date.now(),
    ]);
  }
  async function upload(db, id) {
    if (typeof id !== "string" || !/^[a-f0-9-]{36}$/.test(id))
      fail(400, "invalid_upload_id");
    const r = await db.query(
      "SELECT * FROM mozhi_distribution_uploads WHERE id=?",
      [id],
    );
    const u = r.rows[0];
    if (!u || Date.now() - u.created > 3600000)
      fail(404, "upload_not_found_or_expired");
    const kind = await db.query(
      "SELECT id FROM mozhi_distribution_archive_uploads WHERE id=?",
      [id],
    );
    return { ...u, archive: kind.rows.length === 1 };
  }
  async function parts(db, u) {
    const r = await db.query(
      "SELECT * FROM mozhi_distribution_parts WHERE upload_id=? ORDER BY part",
      [u.id],
    );
    if (r.truncated || r.rows.length !== Math.ceil(u.bytes / CHUNK_SIZE))
      fail(409, "upload_incomplete");
    return r.rows;
  }
  async function getPart(db, p) {
    const bytes = Buffer.from(await db.storage.download(p.object_id ?? p.id));
    if (bytes.length !== p.bytes || digest(bytes) !== p.digest)
      fail(502, "storage_integrity_failure");
    return bytes;
  }
  async function verifyFile(db, f, arch, v) {
    let size = 0;
    const hash = createHash("sha256");
    const chunks = [];
    for (const [i, p] of f.parts.entries()) {
      const bytes = await getPart(db, p);
      if (i === 0 && f.format !== "tar.gz") validateELF(bytes, arch);
      size += bytes.length;
      if (size > configuration(env).max) fail(413, "request_too_large");
      hash.update(bytes);
      if (f.format === "tar.gz") chunks.push(bytes);
    }
    if (size !== f.size || hash.digest("hex") !== f.sha256)
      fail(422, "binary_sha256_mismatch");
    if (f.format === "tar.gz") {
      let inspected;
      try {
        inspected = inspectArchive(Buffer.concat(chunks, size), arch, v);
      } catch {
        fail(422, "invalid_release_archive");
      }
      if (
        f.executable &&
        JSON.stringify(f.executable) !== JSON.stringify(inspected.executable)
      )
        fail(422, "archive_executable_mismatch");
      return inspected;
    }
  }
  async function start(db, b) {
    version(b.version);
    architecture(b.architecture);
    const archive = b.operation === "begin_archive";
    if (
      !SHA.test(b.sha256 ?? "") ||
      !Number.isSafeInteger(b.size) ||
      b.size < 64 ||
      b.size > configuration(env).max
    )
      fail(422, "invalid_binary_metadata");
    if (
      typeof b.release_notes !== "string" ||
      b.release_notes.length > 8192 ||
      typeof b.license_notices !== "string" ||
      !b.license_notices.trim() ||
      b.license_notices.length > 32768
    )
      fail(400, "notes_and_license_notices_required");
    if (
      !["stable", "experimental"].includes(b.channel) ||
      !["run", "file"].includes(b.smoke_mode ?? "run")
    )
      fail(400, "invalid_release_profile");
    const metadata = {
      version: b.version,
      release_date: new Date().toISOString().slice(0, 10),
      status: "draft",
      channel: b.channel,
      notes: b.release_notes,
      notices: b.license_notices,
      smoke_mode: b.smoke_mode ?? "run",
      glibc_min: "2.34",
      files: {},
    };
    await change(
      db,
      {
        action: "upload_begin",
        version: b.version,
        architecture: b.architecture,
      },
      (state) => {
        const r = state.releases[b.version];
        if (
          r &&
          (archive
            ? r.archives?.[b.architecture] ||
              (r.status !== "draft" && !r.files[b.architecture])
            : r.status !== "draft" ||
              r.files[b.architecture] ||
              r.archives?.[b.architecture])
        )
          fail(409, "immutable_or_existing_binary");
        if (
          r &&
          (r.notes !== metadata.notes ||
            r.notices !== metadata.notices ||
            r.channel !== metadata.channel ||
            r.smoke_mode !== metadata.smoke_mode)
        )
          fail(409, "release_metadata_conflict");
        if (!r) {
          if (Object.keys(state.releases).length >= 100)
            fail(507, "release_limit_reached");
          state.releases[b.version] = metadata;
        }
      },
    );
    const id = randomUUID();
    await db.query(
      "INSERT INTO mozhi_distribution_uploads VALUES(?,?,?,?,?,?,?)",
      [id, b.version, b.architecture, b.size, b.sha256, "open", Date.now()],
    );
    if (archive)
      await db.query(
        "INSERT INTO mozhi_distribution_archive_uploads VALUES(?)",
        [id],
      );
    return {
      upload_id: id,
      part_size: CHUNK_SIZE,
      part_count: Math.ceil(b.size / CHUNK_SIZE),
      expires_in: 3600,
      status: "draft",
    };
  }
  async function putPart(db, req, url) {
    const u = await upload(db, url.searchParams.get("upload_id"));
    if (u.state !== "open") fail(409, "upload_not_open");
    const text = url.searchParams.get("part");
    if (!/^(0|[1-9]\d?)$/.test(text ?? "")) fail(400, "invalid_part");
    const index = Number(text);
    if (index >= Math.ceil(u.bytes / CHUNK_SIZE)) fail(400, "invalid_part");
    const bytes = await readBody(req, CHUNK_SIZE);
    if (bytes.length !== Math.min(CHUNK_SIZE, u.bytes - index * CHUNK_SIZE))
      fail(422, "part_size_mismatch");
    const hash = digest(bytes);
    if (req.headers.get("x-content-sha256") !== hash)
      fail(422, "part_sha256_mismatch");
    const old = await db.query(
      "SELECT digest,bytes FROM mozhi_distribution_parts WHERE upload_id=? AND part=?",
      [u.id, index],
    );
    if (old.rows.length) {
      if (old.rows[0].digest !== hash || old.rows[0].bytes !== bytes.length)
        fail(409, "immutable_upload_part");
      return { accepted: true, part: index };
    }
    const stored = await db.storage.upload({
      path: `releases/${u.version}/.staged/${u.id}/${index}-${randomUUID()}`,
      file: bytes,
      mime: "application/octet-stream",
      public: false,
    });
    if (!stored?.id) fail(502, "storage_upload_failed");
    try {
      const inserted = await db.query(
        "INSERT OR IGNORE INTO mozhi_distribution_parts SELECT ?,?,?,?,? WHERE EXISTS(SELECT 1 FROM mozhi_distribution_uploads WHERE id=? AND state='open') RETURNING upload_id,part",
        [u.id, index, stored.id, hash, bytes.length, u.id],
      );
      if (!returned(inserted, { upload_id: u.id, part: index }))
        fail(409, "part_changed_retry");
    } catch (e) {
      await db.storage.delete(stored.id).catch(() => {});
      throw e;
    }
    return { accepted: true, part: index };
  }
  async function complete(db, b) {
    const u = await upload(db, b.upload_id);
    if (u.state === "complete") {
      const { state } = await catalog(db);
      const r = state.releases[u.version];
      if (!r) fail(404, "release_not_found");
      return external(r);
    }
    const grabbed = await db.query(
      "UPDATE mozhi_distribution_uploads SET state='verifying' WHERE id=? AND state='open' RETURNING id",
      [u.id],
    );
    if (!returned(grabbed, { id: u.id })) fail(409, "upload_not_open");
    try {
      const list = await parts(db, u);
      for (const [i, p] of list.entries())
        if (p.part !== i) fail(409, "upload_incomplete");
      const file = {
        filename: u.arch + (u.archive ? ".tar.gz" : ".bin"),
        ...(u.archive ? { format: "tar.gz" } : {}),
        size: u.bytes,
        sha256: u.digest,
        parts: list.map((p) => ({
          id: p.object_id,
          digest: p.digest,
          bytes: p.bytes,
        })),
      };
      const inspected = await verifyFile(db, file, u.arch, u.version);
      if (inspected) file.executable = inspected.executable;
      const result = await change(
        db,
        { action: "upload_complete", version: u.version, architecture: u.arch },
        (state) => {
          const r = state.releases[u.version];
          if (!r) fail(404, "release_not_found");
          if (u.archive) {
            if (r.archives?.[u.arch]) fail(409, "immutable_or_existing_binary");
            if (inspected.notices !== r.notices)
              fail(422, "archive_notices_mismatch");
            const previous = r.files[u.arch];
            if (
              previous &&
              (previous.sha256 !== file.executable.sha256 ||
                previous.size !== file.executable.size)
            )
              fail(422, "archive_executable_mismatch");
            if (r.status !== "draft" && !previous)
              fail(409, "published_release_is_immutable");
            r.archives ??= {};
            r.archives[u.arch] = file;
          } else {
            if (r.status !== "draft" || r.files[u.arch] || r.archives?.[u.arch])
              fail(409, "immutable_or_existing_binary");
            r.files[u.arch] = file;
          }
          return external(r);
        },
      );
      await db.query(
        "UPDATE mozhi_distribution_uploads SET state='complete' WHERE id=?",
        [u.id],
      );
      return result;
    } catch (e) {
      await db
        .query(
          "UPDATE mozhi_distribution_uploads SET state='open' WHERE id=? AND state='verifying'",
          [u.id],
        )
        .catch(() => {});
      throw e;
    }
  }
  async function publish(db, v) {
    const before = await catalog(db);
    const release = before.state.releases[v];
    if (!release) fail(404, "release_not_found");
    if (release.status !== "draft") fail(409, "already_published");
    if (ARCHES.some((a) => !release.archives?.[a] && !release.files[a]))
      fail(409, "both_architectures_required");
    for (const a of ARCHES)
      await verifyFile(db, release.archives?.[a] ?? release.files[a], a, v);
    const snapshot = JSON.stringify(release);
    return change(db, { action: "publish", version: v }, (state) => {
      const r = state.releases[v];
      if (!r || JSON.stringify(r) !== snapshot)
        fail(409, "release_changed_retry");
      r.status = "published";
      r.published_at = new Date().toISOString();
      state.latest = v;
      return external(r);
    });
  }
  async function download(db, v, arch, req, archive = false) {
    const { state } = await catalog(db);
    const requested = v;
    if (v === "latest") v = state.latest;
    const r = state.releases[v];
    if (
      !r ||
      r.status !== "published" ||
      !(archive ? r.archives?.[arch] : r.files[arch])
    )
      fail(404, "release_not_found");
    const f = archive ? r.archives[arch] : r.files[arch];
    if (f.size > configuration(env).max) fail(503, "unsupported_release_size");
    if (req.headers.has("range")) fail(416, "ranges_not_supported");
    const h = {
      "Content-Type": archive ? "application/gzip" : "application/octet-stream",
      "Content-Length": String(f.size),
      "Content-Disposition": `attachment; filename="${f.filename}"`,
      "X-Content-Type-Options": "nosniff",
      ETag: `"${f.sha256}"`,
      "X-Checksum-SHA256": f.sha256,
      "Cache-Control":
        requested === "latest"
          ? "no-store"
          : "public, max-age=31536000, immutable",
    };
    if (req.method === "HEAD") return new Response(null, { headers: h });
    // Each officially stored SDK object is <=1 MiB; SDK downloads buffer one
    // object, while the public response is streamed and stays below Netlify 20 MB.
    let index = 0;
    const first = await getPart(db, f.parts[0]);
    let canceled = false;
    const deadline = Date.now() + 45000;
    const stream = new ReadableStream({
      async pull(controller) {
        try {
          if (canceled) return;
          if (Date.now() > deadline) fail(504, "download_deadline");
          if (index === f.parts.length) {
            controller.close();
            return;
          }
          const bytes = index === 0 ? first : await getPart(db, f.parts[index]);
          index++;
          if (!canceled) controller.enqueue(bytes);
        } catch {
          controller.error(new Error("download_integrity_or_storage_failure"));
        }
      },
      cancel() {
        canceled = true;
      },
    });
    return new Response(stream, { headers: h });
  }
  async function handleInner(req, { ip = "unknown" } = {}) {
    const requestId = context.getStore().requestId;
    try {
      const url = new URL(req.url);
      if (url.pathname.length > 200 || /%2f|%5c|%00|%2e/i.test(url.pathname))
        fail(400, "invalid_path");
      if (
        url.pathname.startsWith("/apt/") ||
        url.pathname.startsWith("/api/apt/")
      )
        return await apt.handle(req);
      configuration(env);
      const write = !["GET", "HEAD"].includes(req.method);
      const privateRead = url.searchParams.has("draft");
      const isHealth =
        ["/api/health", "/api/database/health"].includes(url.pathname) &&
        req.method === "GET";
      const db = await dbReady(write || privateRead || isHealth, isHealth);
      if (write) await rate(db, ip);
      if (isHealth) {
        const info = await db.connectInfo();
        if (info.connected !== true) fail(503, "nxdb_unavailable");
        return json(
          {
            status: "ok",
            backend: "node",
            ...(url.pathname === "/api/database/health"
              ? { database: "connected" }
              : {
                  nxdb: "connected",
                  sdk: { package: "nxmirror-db", version: SDK_VERSION },
                }),
            binary_storage: "private_startup_round_trip_verified",
            atomic_catalog_cas: "startup_concurrent_probe_passed",
          },
          200,
          { "X-Mozhi-CAS-Proof": "returning-owner-v2" },
        );
      }
      const { state } = await catalog(db);
      if (url.pathname === "/api/releases" && req.method === "GET")
        return json({
          releases: Object.values(state.releases)
            .filter((r) => r.status === "published")
            .sort((a, b) => b.published_at.localeCompare(a.published_at))
            .map(external),
        });
      if (
        ["/api/releases/latest", "/latest.json"].includes(url.pathname) &&
        req.method === "GET"
      ) {
        const r = state.releases[state.latest];
        if (!r || r.status !== "published") fail(404, "no_published_release");
        return json(external(r));
      }
      const binary =
        /^\/(latest|\d+\.\d+\.\d+)\/(linux-aarch64|linux-x86_64)\.(bin|tar\.gz)$/.exec(
          url.pathname,
        );
      if (binary && ["GET", "HEAD"].includes(req.method)) {
        if (binary[1] !== "latest") version(binary[1]);
        return await download(
          db,
          binary[1],
          binary[2],
          req,
          binary[3] === "tar.gz",
        );
      }
      if (url.pathname === "/api/releases/upload" && req.method === "POST") {
        if (url.searchParams.has("part"))
          return json(await putPart(db, req, url));
        const b = await readJSON(req);
        if (["begin", "begin_archive"].includes(b.operation))
          return json(await start(db, b), 201);
        if (b.operation === "complete") return json(await complete(db, b));
        fail(400, "invalid_upload_operation");
      }
      const match =
        /^\/api\/releases\/(\d+\.\d+\.\d+)(?:\/(publish|rollback))?$/.exec(
          url.pathname,
        ) ?? /^\/(\d+\.\d+\.\d+)\/metadata\.json$/.exec(url.pathname);
      if (match) {
        const v = version(match[1]);
        const r = state.releases[v];
        if (!r || (r.status !== "published" && !privateRead && !write))
          fail(404, "release_not_found");
        if (req.method === "GET" && !match[2]) return json(external(r));
        if (req.method === "POST" && match[2] === "publish")
          return json(await publish(db, v));
        if (req.method === "POST" && match[2] === "rollback")
          return json(
            await change(db, { action: "rollback", version: v }, (s) => {
              const target = s.releases[v];
              if (!target || target.status !== "published")
                fail(409, "published_target_required");
              s.latest = v;
              return external(target);
            }),
          );
        if (req.method === "DELETE" && !match[2]) {
          await change(db, { action: "draft_delete", version: v }, (s) => {
            const target = s.releases[v];
            if (!target) fail(404, "release_not_found");
            if (target.status !== "draft" || s.latest === v)
              fail(409, "published_release_is_immutable");
            delete s.releases[v];
          });
          return json({ deleted: v });
        }
      }
      fail(404, "not_found");
    } catch (e) {
      const status = e instanceof Failure ? e.status : 503;
      const code =
        e instanceof Failure ? e.code : "storage_or_database_unavailable";
      if (status === 503) readyUntil = 0;
      log({
        event: "distribution_error",
        request_id: requestId,
        status,
        code,
      });
      return json(
        {
          error:
            new URL(req.url).pathname === "/api/database/health"
              ? code.replace(/^nxdb_/, "database_")
              : code,
          request_id: requestId,
          ...(code === "backend_not_configured"
            ? { missing_configuration: missingConfiguration(env) }
            : {}),
        },
        status,
      );
    }
  }
  function handle(req, options) {
    const requestId = randomUUID();
    const previewDiagnostics =
      env.CONTEXT !== "production" &&
      (env.CONTEXT === "deploy-preview" ||
        /^deploy-preview-\d+--cbmz\.netlify\.app$/.test(
          new URL(req.url).hostname,
        ));
    return context.run({ requestId, previewDiagnostics }, async () => {
      const response = await handleInner(req, options);
      response.headers.set("X-Request-ID", requestId);
      response.headers.set("X-Mozhi-Backend-Revision", "cas-returning-v3-diag");
      response.headers.set("X-Mozhi-Archive-Format", "tar.gz-v1");
      if (
        context.getStore().previewDiagnostics &&
        response.status === 503 &&
        context.getStore().probeTrace?.length
      )
        response.headers.set(
          "X-Mozhi-Preview-Probe-Trace",
          Buffer.from(
            JSON.stringify(context.getStore().probeTrace).replaceAll(
              "nxdb_",
              new URL(req.url).pathname === "/api/database/health"
                ? "database_"
                : "nxdb_",
            ),
          ).toString("base64url"),
        );
      return response;
    });
  }
  return { handle };
}
