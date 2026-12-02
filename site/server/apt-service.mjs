// APT administration is authenticated and isolated from the legacy keyless API.
// Private signing keys are deliberately NEVER read by this server module.
import { timingSafeEqual, createHash, randomUUID } from "node:crypto";
import { Failure, returned } from "./nxdb-safety.mjs";
import {
  APT_ARCHES,
  NATIVE_ARCH,
  aptVersion,
  inspectDeb,
  sha256,
} from "./apt-format.mjs";
import { trustedAptKey, verifySnapshot } from "./apt-signatures.mjs";
export const APT_SCHEMA = `
CREATE TABLE IF NOT EXISTS mozhi_apt_state(id INTEGER PRIMARY KEY CHECK(id=1),revision INTEGER NOT NULL,active TEXT,history TEXT NOT NULL);
INSERT OR IGNORE INTO mozhi_apt_state VALUES(1,0,NULL,'[]');
CREATE TABLE IF NOT EXISTS mozhi_apt_uploads(id TEXT PRIMARY KEY,version TEXT NOT NULL,arch TEXT NOT NULL,size INTEGER NOT NULL,digest TEXT NOT NULL,created INTEGER NOT NULL,state TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS mozhi_apt_parts(upload_id TEXT NOT NULL,part INTEGER NOT NULL,data TEXT NOT NULL,PRIMARY KEY(upload_id,part));
CREATE TABLE IF NOT EXISTS mozhi_apt_packages(filename TEXT PRIMARY KEY,data TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS mozhi_apt_snapshots(id TEXT PRIMARY KEY,data TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS mozhi_apt_snapshot_intents(id TEXT PRIMARY KEY,created INTEGER NOT NULL);`;
const fail = (status, code) => {
  throw new Failure(status, code);
};
const must = (condition, status = 422, code = "invalid_apt_request") => {
  if (!condition) fail(status, code);
};
const json = (data, status = 200) =>
  Response.json(data, {
    status,
    headers: {
      "Cache-Control": "no-store",
      "X-Content-Type-Options": "nosniff",
    },
  });
const uuid = /^[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}$/;
const hash = /^[a-f0-9]{64}$/;
const PART = 1048576;
async function body(req, max) {
  const declared = req.headers.get("content-length");
  must(
    declared === null || (/^\d+$/.test(declared) && Number(declared) <= max),
    413,
    "apt_request_too_large",
  );
  const result = [];
  const deadline = Date.now() + 8000;
  let size = 0;
  const reader = req.body?.getReader();
  if (!reader) return Buffer.alloc(0);
  try {
    while (true) {
      let timer, r;
      try {
        r = await Promise.race([
          reader.read(),
          new Promise((_, reject) => {
            timer = setTimeout(
              () => reject(new Failure(408, "apt_request_body_timeout")),
              Math.max(1, deadline - Date.now()),
            );
          }),
        ]);
      } finally {
        clearTimeout(timer);
      }
      if (r.done) break;
      size += r.value.length;
      must(size <= max, 413, "apt_request_too_large");
      result.push(Buffer.from(r.value));
    }
  } finally {
    void reader.cancel().catch(() => {});
    reader.releaseLock();
  }
  return Buffer.concat(result, size);
}
async function input(req) {
  try {
    return JSON.parse((await body(req, 2097152)).toString("utf8"));
  } catch (e) {
    if (e instanceof Failure) throw e;
    fail(400, "invalid_apt_json");
  }
}
export function createAptService({ env, dbReady, guard, getRelease, log }) {
  function authorize(req) {
    const token = env.MOZHI_APT_ADMIN_TOKEN;
    must(
      typeof token === "string" && /^[A-Za-z0-9_-]{43,128}$/.test(token),
      503,
      "apt_admin_not_configured",
    );
    const candidate =
      /^Bearer ([A-Za-z0-9_-]{43,128})$/.exec(
        req.headers.get("authorization") ?? "",
      )?.[1] ?? "";
    const digest = (v) => createHash("sha256").update(v).digest();
    must(
      timingSafeEqual(digest(candidate), digest(token)),
      401,
      "apt_authentication_required",
    );
  }
  async function key() {
    try {
      const encoded = env.MOZHI_APT_PUBLIC_KEY_B64;
      must(
        typeof encoded === "string" && encoded.length <= 45000,
        503,
        "apt_signing_not_configured",
      );
      const armored = Buffer.from(encoded, "base64").toString("utf8");
      const parsed = await trustedAptKey(armored, env.MOZHI_APT_FINGERPRINT);
      return { armored, fingerprint: parsed.getFingerprint() };
    } catch (e) {
      if (e instanceof Failure) throw e;
      fail(503, "apt_signing_not_configured");
    }
  }
  async function state(db) {
    const r = await db.query(
      "SELECT revision,active,history FROM mozhi_apt_state WHERE id=1",
    );
    must(!r.truncated && r.rows.length === 1, 503, "apt_state_unavailable");
    const row = r.rows[0];
    const history = JSON.parse(row.history);
    must(
      Array.isArray(history) &&
        history.length <= 64 &&
        history.every((s) => hash.test(s)),
      503,
      "apt_state_invalid",
    );
    return { ...row, history };
  }
  async function snapshot(db, id) {
    must(hash.test(id), 404, "apt_snapshot_not_found");
    const r = await db.query(
      "SELECT data FROM mozhi_apt_snapshots WHERE id=?",
      [id],
    );
    must(!r.truncated && r.rows.length === 1, 404, "apt_snapshot_not_found");
    return JSON.parse(r.rows[0].data);
  }
  async function publishedSnapshots(db, s) {
    if (!s.history.length) return [];
    const rows = await db.query(
      `SELECT data FROM mozhi_apt_snapshots WHERE id IN (${s.history.map(() => "?").join(",")})`,
      s.history,
    );
    must(
      !rows.truncated && rows.rows.length === s.history.length,
      503,
      "apt_history_unavailable",
    );
    return rows.rows.map((r) => JSON.parse(r.data));
  }
  async function release(db, v, arch) {
    let r;
    try {
      aptVersion(v);
      r = await getRelease(db, v);
    } catch {
      fail(422, "apt_source_release_invalid");
    }
    must(
      r?.status === "published" &&
        r.channel === "stable" &&
        r.smoke_mode === "run" &&
        r.glibc_min === "2.34",
      409,
      "apt_published_stable_release_required",
    );
    const file =
      r.archives?.[NATIVE_ARCH[arch]] ?? r.files?.[NATIVE_ARCH[arch]];
    must(file, 409, "apt_source_architecture_missing");
    return {
      release: r,
      identity: file.executable ?? { sha256: file.sha256, size: file.size },
    };
  }
  async function object(db, descriptor) {
    const b = Buffer.from(await db.storage.download(descriptor.id));
    must(
      b.length === descriptor.size && sha256(b) === descriptor.sha256,
      503,
      "apt_storage_integrity_failed",
    );
    return b;
  }
  async function store(db, path, bytes) {
    const uploaded = await db.storage.upload({
      path,
      file: bytes,
      mime: "application/octet-stream",
      public: false,
    });
    must(
      typeof uploaded?.id === "string" &&
        uploaded.id &&
        uploaded.public !== true,
      503,
      "apt_private_storage_required",
    );
    const d = { id: uploaded.id, size: bytes.length, sha256: sha256(bytes) };
    await object(db, d);
    return d;
  }
  async function session(db, id) {
    must(uuid.test(id), 400, "invalid_apt_upload_id");
    const r = await db.query("SELECT * FROM mozhi_apt_uploads WHERE id=?", [
      id,
    ]);
    must(!r.truncated && r.rows.length === 1, 404, "apt_upload_not_found");
    const u = r.rows[0];
    must(Date.now() - u.created < 3600000, 410, "apt_upload_expired");
    return u;
  }
  async function packageByFilename(db, filename) {
    const r = await db.query(
      "SELECT data FROM mozhi_apt_packages WHERE filename=?",
      [filename],
    );
    must(!r.truncated && r.rows.length === 1, 404, "apt_package_not_found");
    return JSON.parse(r.rows[0].data);
  }
  async function activate(db, s, id) {
    const history = [...new Set([...s.history, id])];
    must(history.length <= 64, 507, "apt_history_capacity");
    const result = await db.query(
      "UPDATE mozhi_apt_state SET revision=revision+1,active=?,history=? WHERE id=1 AND revision=? RETURNING revision,active",
      [id, JSON.stringify(history), s.revision],
    );
    must(
      returned(result, { revision: Number(s.revision) + 1, active: id }),
      409,
      "apt_concurrent_change",
    );
    const persisted = await state(db);
    must(
      persisted.active === id &&
        Number(persisted.revision) === Number(s.revision) + 1,
      503,
      "apt_commit_verification_failed",
    );
    log({ event: "apt_snapshot_activated", revision: persisted.revision });
    return json({ snapshot: id, revision: persisted.revision });
  }
  async function publicFile(
    db,
    descriptor,
    req,
    { type = "application/octet-stream", immutable = false, filename } = {},
  ) {
    must(!req.headers.has("range"), 416, "apt_ranges_not_supported");
    const headers = {
      "Content-Type": type,
      "Content-Length": String(descriptor.size),
      "X-Checksum-SHA256": descriptor.sha256,
      ETag: `"${descriptor.sha256}"`,
      "Cache-Control": immutable
        ? "public, max-age=31536000, immutable"
        : "no-store",
      "X-Content-Type-Options": "nosniff",
      ...(filename
        ? { "Content-Disposition": `attachment; filename="${filename}"` }
        : {}),
    };
    if (req.method === "HEAD") return new Response(null, { headers });
    const parts = descriptor.parts ?? [descriptor];
    let at = 0;
    const deadline = Date.now() + 45000;
    const first = await object(db, parts[0]);
    return new Response(
      new ReadableStream({
        async pull(controller) {
          try {
            must(Date.now() < deadline, 503, "apt_download_timeout");
            if (at === parts.length) {
              controller.close();
              return;
            }
            controller.enqueue(at === 0 ? first : await object(db, parts[at]));
            at++;
          } catch {
            controller.error(new Error("apt_download_integrity_failed"));
          }
        },
      }),
      { headers },
    );
  }
  async function handle(req) {
    const url = new URL(req.url),
      path = url.pathname;
    must(
      path.length <= 220 && !/%|\\|\.\./.test(path),
      400,
      "invalid_apt_path",
    );
    const admin = path.startsWith("/api/apt/") && path !== "/api/apt/status";
    if (admin) {
      authorize(req);
      must(["POST", "PUT"].includes(req.method), 405, "apt_method_not_allowed");
    } else must(["GET", "HEAD"].includes(req.method), 405, "apt_read_only");
    const trusted = await key();
    if (path === "/apt/key.gpg")
      return new Response(req.method === "HEAD" ? null : trusted.armored, {
        headers: {
          "Content-Type": "application/pgp-keys",
          "Cache-Control": "public, max-age=300",
          "X-Content-Type-Options": "nosniff",
        },
      });
    const critical = admin;
    const db = await dbReady(
      critical,
      admin && ["/api/apt/publish", "/api/apt/rollback"].includes(path),
    );
    if (path === "/api/apt/status") {
      const s = await state(db);
      if (!s.active)
        return json(
          {
            available: false,
            reason: "no_published_stable_snapshot",
            revision: s.revision,
            fingerprint: trusted.fingerprint,
          },
          404,
        );
      const active = await snapshot(db, s.active);
      const available = Date.parse(active.valid_until) > Date.now();
      return json(
        {
          available,
          reason: available ? null : "signed_metadata_expired",
          version: active.version,
          architectures: active.architectures,
          revision: s.revision,
          snapshot: s.active,
          fingerprint: trusted.fingerprint,
          valid_until: active.valid_until,
          packages: active.packages.map(
            ({ filename, architecture, version, size, sha256: sha }) => ({
              url: "/apt/" + filename,
              architecture,
              version,
              size,
              sha256: sha,
            }),
          ),
        },
        available ? 200 : 503,
      );
    }
    if (admin)
      return guard.scope(randomUUID(), Date.now() + 45000, async () => {
        if (path === "/api/apt/uploads" && req.method === "POST") {
          const b = await input(req);
          must(
            APT_ARCHES.includes(b.architecture) &&
              Number.isSafeInteger(b.size) &&
              b.size >= 64 &&
              b.size <= 16777216 &&
              hash.test(b.sha256),
          );
          await release(db, b.version, b.architecture);
          const id = randomUUID();
          await db.query(
            "INSERT INTO mozhi_apt_uploads VALUES(?,?,?,?,?,?,?)",
            [
              id,
              b.version,
              b.architecture,
              b.size,
              b.sha256,
              Date.now(),
              "open",
            ],
          );
          return json(
            {
              upload_id: id,
              part_size: PART,
              part_count: Math.ceil(b.size / PART),
            },
            201,
          );
        }
        const part =
          /^\/api\/apt\/uploads\/([a-f0-9-]+)\/parts\/(\d{1,2})$/.exec(path);
        if (part && req.method === "PUT") {
          const u = await session(db, part[1]),
            index = Number(part[2]);
          must(
            u.state === "open" && index < Math.ceil(u.size / PART),
            409,
            "apt_upload_not_open",
          );
          const bytes = await body(req, PART);
          must(
            bytes.length === Math.min(PART, u.size - index * PART) &&
              sha256(bytes) === req.headers.get("x-content-sha256"),
            422,
            "apt_part_checksum_mismatch",
          );
          const previous = await db.query(
            "SELECT data FROM mozhi_apt_parts WHERE upload_id=? AND part=?",
            [u.id, index],
          );
          if (previous.rows.length) {
            const p = JSON.parse(previous.rows[0].data);
            must(
              p.sha256 === sha256(bytes) && p.size === bytes.length,
              409,
              "apt_part_immutable",
            );
            return json({ accepted: true });
          }
          const d = await store(
            db,
            `mozhi-apt/staging/${u.id}/${index}-${randomUUID()}`,
            bytes,
          );
          const inserted = await db.query(
            "INSERT OR IGNORE INTO mozhi_apt_parts VALUES(?,?,?) RETURNING upload_id,part",
            [u.id, index, JSON.stringify(d)],
          );
          must(
            returned(inserted, { upload_id: u.id, part: index }),
            409,
            "apt_part_changed_retry",
          );
          return json({ accepted: true });
        }
        const complete = /^\/api\/apt\/uploads\/([a-f0-9-]+)\/complete$/.exec(
          path,
        );
        if (complete && req.method === "POST") {
          const u = await session(db, complete[1]);
          const source = await release(db, u.version, u.arch);
          const rows = await db.query(
            "SELECT part,data FROM mozhi_apt_parts WHERE upload_id=? ORDER BY part",
            [u.id],
          );
          must(
            !rows.truncated && rows.rows.length === Math.ceil(u.size / PART),
            409,
            "apt_upload_incomplete",
          );
          const parts = rows.rows.map((r, i) => {
            must(r.part === i);
            return JSON.parse(r.data);
          });
          const chunks = [];
          for (const p of parts) chunks.push(await object(db, p));
          const bytes = Buffer.concat(chunks);
          must(
            bytes.length === u.size && sha256(bytes) === u.digest,
            422,
            "apt_package_checksum_mismatch",
          );
          let info;
          try {
            info = inspectDeb(bytes, {
              version: u.version,
              arch: u.arch,
              binary_sha256: source.identity.sha256,
              binary_size: source.identity.size,
              notices: source.release.notices,
              channel: "stable",
            });
          } catch {
            fail(422, "invalid_apt_debian_package");
          }
          const data = { ...info, parts };
          const old = await db.query(
            "SELECT data FROM mozhi_apt_packages WHERE filename=?",
            [info.filename],
          );
          if (old.rows.length) {
            const existing = JSON.parse(old.rows[0].data);
            must(existing.sha256 === info.sha256, 409, "apt_package_immutable");
            return json(info);
          }
          const inserted = await db.query(
            "INSERT OR IGNORE INTO mozhi_apt_packages VALUES(?,?) RETURNING filename",
            [info.filename, JSON.stringify(data)],
          );
          must(
            returned(inserted, { filename: info.filename }),
            409,
            "apt_package_changed_retry",
          );
          await db.query(
            "UPDATE mozhi_apt_uploads SET state='complete' WHERE id=?",
            [u.id],
          );
          return json(info);
        }
        if (path === "/api/apt/publish" && req.method === "POST") {
          const b = await input(req),
            s = await state(db);
          must(
            Number.isSafeInteger(b.expected_revision) &&
              b.expected_revision === s.revision,
            409,
            "apt_concurrent_change",
          );
          must(
            Array.isArray(b.architectures) &&
              Array.isArray(b.packages) &&
              b.packages.length === b.architectures.length &&
              b.packages.length >= 1 &&
              b.packages.length <= 2,
          );
          const packages = [];
          for (const p of b.packages) {
            must(APT_ARCHES.includes(p.architecture));
            aptVersion(p.version);
            const d = await packageByFilename(
              db,
              `pool/main/mozhi_${p.version}_${p.architecture}.deb`,
            );
            must(d.sha256 === p.sha256);
            const source = await release(db, p.version, p.architecture);
            const chunks = [];
            let size = 0;
            for (const part of d.parts) {
              size += part.size;
              must(size <= 16777216);
              chunks.push(await object(db, part));
            }
            const bytes = Buffer.concat(chunks);
            must(
              sha256(bytes) === d.sha256 && bytes.length === d.size,
              503,
              "apt_storage_integrity_failed",
            );
            try {
              inspectDeb(bytes, {
                version: d.version,
                arch: d.architecture,
                binary_sha256: source.identity.sha256,
                binary_size: source.identity.size,
                notices: source.release.notices,
                channel: "stable",
              });
            } catch {
              fail(422, "invalid_apt_debian_package");
            }
            packages.push(d);
          }
          must(
            new Set(packages.map((p) => p.version)).size === 1 &&
              new Set(packages.map((p) => p.architecture)).size ===
                packages.length &&
              b.architectures.every((a) =>
                packages.some((p) => p.architecture === a),
              ),
            422,
            "incomplete_apt_snapshot",
          );
          must(
            b.files && typeof b.files === "object" && !Array.isArray(b.files),
          );
          const files = Object.create(null);
          for (const [name, value] of Object.entries(b.files)) {
            must(
              typeof value === "string" &&
                value.length <= 700000 &&
                /^[A-Za-z0-9+/]*={0,2}$/.test(value),
            );
            files[name] = Buffer.from(value, "base64");
            must(files[name].toString("base64") === value);
          }
          let verified;
          try {
            verified = await verifySnapshot({
              files,
              packages,
              architectures: b.architectures,
              publicKey: trusted.armored,
              fingerprint: trusted.fingerprint,
            });
          } catch {
            fail(422, "apt_signed_snapshot_invalid");
          }
          let snap;
          const existing = await db.query(
            "SELECT data FROM mozhi_apt_snapshots WHERE id=?",
            [verified.id],
          );
          if (existing.rows.length) {
            snap = JSON.parse(existing.rows[0].data);
            must(
              snap.fingerprint === trusted.fingerprint,
              409,
              "apt_snapshot_trust_identity_changed",
            );
            const retained = {};
            for (const [name, d] of Object.entries(snap.files))
              retained[name] = await object(db, d);
            try {
              await verifySnapshot({
                files: retained,
                packages: snap.packages,
                architectures: snap.architectures,
                publicKey: trusted.armored,
                fingerprint: trusted.fingerprint,
              });
            } catch {
              fail(409, "apt_retained_snapshot_invalid");
            }
          } else {
            await db.query(
              "INSERT OR IGNORE INTO mozhi_apt_snapshot_intents VALUES(?,?)",
              [verified.id, Date.now()],
            );
            const stored = {};
            for (const [name, bytes] of Object.entries(files))
              stored[name] = await store(
                db,
                `mozhi-apt/snapshots/${verified.id}/${name}`,
                bytes,
              );
            snap = {
              ...verified,
              version: packages[0].version,
              architectures: [...b.architectures].sort(),
              packages,
              files: stored,
            };
            const inserted = await db.query(
              "INSERT OR IGNORE INTO mozhi_apt_snapshots VALUES(?,?) RETURNING id",
              [verified.id, JSON.stringify(snap)],
            );
            must(
              returned(inserted, { id: verified.id }),
              409,
              "apt_snapshot_changed_retry",
            );
          }
          return activate(db, s, snap.id);
        }
        if (path === "/api/apt/rollback" && req.method === "POST") {
          const b = await input(req),
            s = await state(db);
          must(
            b.expected_revision === s.revision,
            409,
            "apt_concurrent_change",
          );
          must(
            s.history.includes(b.snapshot),
            404,
            "apt_published_snapshot_required",
          );
          const snap = await snapshot(db, b.snapshot);
          const files = {};
          for (const [name, d] of Object.entries(snap.files))
            files[name] = await object(db, d);
          try {
            await verifySnapshot({
              files,
              packages: snap.packages,
              architectures: snap.architectures,
              publicKey: trusted.armored,
              fingerprint: trusted.fingerprint,
            });
          } catch {
            fail(409, "apt_rollback_snapshot_expired_or_invalid");
          }
          return activate(db, s, b.snapshot);
        }
        fail(404, "apt_endpoint_not_found");
      });
    const s = await state(db);
    must(s.active, 404, "apt_repository_not_published");
    const active = await snapshot(db, s.active);
    const relative = path.replace(/^\/apt\/dists\/stable\//, "");
    if (relative !== path && Object.hasOwn(active.files, relative))
      return publicFile(db, active.files[relative], req, {
        type: relative.endsWith(".gz")
          ? "application/gzip"
          : "text/plain; charset=utf-8",
      });
    const byHash =
      /^\/apt\/dists\/stable\/(main\/binary-(?:amd64|arm64))\/by-hash\/SHA256\/([a-f0-9]{64})$/.exec(
        path,
      );
    const pool =
      /^\/apt\/(pool\/main\/mozhi_\d+\.\d+\.\d+_(?:amd64|arm64)\.deb)$/.exec(
        path,
      );
    if (byHash || pool) {
      for (const snap of await publishedSnapshots(db, s)) {
        if (byHash) {
          for (const [name, d] of Object.entries(snap.files))
            if (name.startsWith(byHash[1] + "/") && d.sha256 === byHash[2])
              return publicFile(db, d, req, {
                immutable: true,
                type: name.endsWith(".gz") ? "application/gzip" : "text/plain",
              });
        }
        if (pool) {
          const p = snap.packages.find((p) => p.filename === pool[1]);
          if (p)
            return publicFile(db, p, req, {
              immutable: true,
              filename: p.filename.split("/").at(-1),
            });
        }
      }
    }
    fail(404, "apt_file_not_found");
  }
  return { handle };
}
