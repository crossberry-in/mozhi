// mzpm Cloud — official package registry API.
// Mounted at https://cbmozhi.netlify.app/mzpm/api/* (netlify.toml rewrite to
// this function). NxDB is strictly backend-private; browsers and CLI clients
// only ever see these endpoints.
import { openDb, ensureSchema, sha256Hex, eventualRead } from "./mzpm/db.mjs";
import {
  validateUsername, validateEmail, validatePassword, hashPassword, verifyPassword,
  newToken, tokenHash, tokenPrefix, sessionCookie, clearSessionCookie,
  checkRate, rateLimitResponse, requireAuth, authenticate, json, errorJson, HttpError,
} from "./mzpm/auth.mjs";
import {
  validatePkgName, validateSemver, getPackage, getOwners, requireRole, canRead,
  publishPackage, recordDownload, latestVersion, searchPackages, registryStats,
  RELEASE_TAGS, ROLES,
} from "./mzpm/packages.mjs";
import { publicKeyPem, keyId, canonicalDescriptor } from "./mzpm/sign.mjs";
import { randomBytes, randomUUID, timingSafeEqual } from "node:crypto";

const LIMITS_GENERAL = [["general", 60_000, 300]];
const LIMITS_AUTH = [["auth", 15 * 60_000, 30]];
const LIMITS_REGISTER = [["register", 60 * 60_000, 8]];
const LIMITS_PUBLISH = [["publish", 60 * 60_000, 60]];

const AUDIT_ACTIONS = new Set([
  "register", "login", "login_failed", "logout", "token_created", "token_revoked",
  "account_updated", "account_deleted", "email_verified", "publish", "yank",
  "deprecate", "owner_added", "owner_removed", "download", "private_access",
]);

const SECURITY_HEADERS = {
  "x-content-type-options": "nosniff",
  "x-frame-options": "DENY",
  "referrer-policy": "strict-origin-when-cross-origin",
  "cache-control": "no-store",
};

function withHeaders(res) {
  for (const [k, v] of Object.entries(SECURITY_HEADERS)) res.headers.set(k, v);
  return res;
}

async function audit(db, actor, action, target, detail, ip) {
  if (!AUDIT_ACTIONS.has(action)) action = "other";
  await db.query(
    `INSERT INTO mzpm_audit (actor, action, target, detail, ip, created_at) VALUES (?, ?, ?, ?, ?, ?)`,
    [String(actor || "anonymous").slice(0, 80), action, String(target || "").slice(0, 200),
     String(detail || "").slice(0, 800), String(ip || "").slice(0, 64), Date.now()],
  ).catch(() => {});
}

async function readBody(req, maxBytes) {
  const lenHeader = Number(req.headers.get("content-length") || "0");
  if (lenHeader > maxBytes) {
    throw new HttpError("too_large", `Request body exceeds ${Math.floor(maxBytes / 1024)} KiB.`, 413);
  }
  const buf = Buffer.from(await req.arrayBuffer());
  if (buf.length > maxBytes) {
    throw new HttpError("too_large", `Request body exceeds ${Math.floor(maxBytes / 1024)} KiB.`, 413);
  }
  return buf;
}

async function readJson(req, maxBytes = 64 * 1024) {
  const buf = await readBody(req, maxBytes);
  try { return JSON.parse(buf.toString("utf8") || "{}"); } catch {
    throw new HttpError("bad_request", "Request body must be valid JSON.", 400);
  }
}

function clientIp(req) {
  return (
    req.headers.get("x-nf-client-connection-ip") ||
    req.headers.get("x-forwarded-for")?.split(",")[0]?.trim() ||
    "0.0.0.0"
  );
}

// ---------------------------------------------------------------- handlers

async function handleRegister(db, req, url, ip) {
  const rate = await checkRate(db, LIMITS_REGISTER, ip);
  if (!rate.ok) return rateLimitResponse();
  const body = await readJson(req);
  const username = String(body.username || "").trim();
  const email = String(body.email || "").trim().toLowerCase();
  const password = String(body.password || "");

  const uErr = validateUsername(username);
  if (uErr) return errorJson("invalid_username", uErr, 422);
  const eErr = validateEmail(email);
  if (eErr) return errorJson("invalid_email", eErr, 422);
  const pErr = validatePassword(password);
  if (pErr) return errorJson("invalid_password", pErr, 422);

  const existing = await db.query(`SELECT id, username, email FROM mzpm_users WHERE username = ? OR email = ?`, [username, email]);
  if (existing.rows.length) {
    const clash = existing.rows[0].username === username ? "username" : "email";
    return errorJson(`${clash}_taken`, `That ${clash} is already registered.`, 409);
  }

  const now = Date.now();
  const hash = hashPassword(password);
  const { lastInsertRowid } = await db.query(
    `INSERT INTO mzpm_users (username, email, password_hash, created_at, email_verified, role, suspended, settings)
     VALUES (?, ?, ?, ?, 0, 'user', 0, '{}')`,
    [username, email, hash, now],
  );
  const userId = Number(lastInsertRowid);

  // Email verification token (delivered by email when SMTP/API configured).
  const verifyToken = randomBytes(24).toString("hex");
  await db.query(`INSERT INTO mzpm_email_verify (token, user_id, expires, used) VALUES (?, ?, ?, 0)`, [verifyToken, userId, now + 24 * 3600_000]);
  const emailed = await maybeEmail(db, email, username, verifyToken);

  // Session token so register → publish works immediately.
  const token = newToken();
  await db.query(
    `INSERT INTO mzpm_tokens (user_id, token_hash, prefix, name, kind, scopes, created_at) VALUES (?, ?, ?, ?, 'session', 'publish', ?)`,
    [userId, tokenHash(token), tokenPrefix(token), "registration session", now],
  );
  await audit(db, username, "register", `user:${username}`, "account created", ip);

  const res = json({
    ok: true,
    username,
    token,
    token_prefix: tokenPrefix(token),
    email_verification: emailed ? { sent: true } : { sent: false, verify_token: verifyToken, note: "Email delivery is not configured on this registry; verify with the token above or from your dashboard." },
    next: ["mzpm login", "mzpm publish"],
  }, 201);
  res.headers.append("set-cookie", sessionCookie(token));
  return res;
}

async function maybeEmail(db, email, username, verifyToken) {
  const url = process.env.MZPM_EMAIL_API_URL;
  if (!url) return false;
  try {
    const res = await fetch(url, {
      method: "POST",
      headers: {
        "content-type": "application/json",
        ...(process.env.MZPM_EMAIL_API_KEY ? { authorization: `Bearer ${process.env.MZPM_EMAIL_API_KEY}` } : {}),
      },
      body: JSON.stringify({
        to: email,
        subject: "Verify your mzpm Cloud account",
        text: `Welcome to mzpm Cloud, ${username}! Verify your email: https://cbmozhi.netlify.app/mzpm/verify?token=${verifyToken}\nThis link expires in 24 hours.`,
      }),
    });
    return res.ok;
  } catch {
    return false;
  }
}

async function handleLogin(db, req, url, ip) {
  const rate = await checkRate(db, LIMITS_AUTH, ip);
  if (!rate.ok) return rateLimitResponse();
  const body = await readJson(req);
  const identifier = String(body.username || body.email || "").trim().toLowerCase();
  const password = String(body.password || "");
  if (!identifier || !password) return errorJson("bad_request", "username and password are required.", 422);

  const userRate = await checkRate(db, [["login_user", 15 * 60_000, 10]], ip, identifier);
  if (!userRate.ok) return rateLimitResponse();

  const { rows } = await db.query(`SELECT * FROM mzpm_users WHERE username = ? OR email = ?`, [identifier, identifier]);
  const user = rows[0];
  if (!user || !verifyPassword(password, user.password_hash)) {
    await audit(db, identifier, "login_failed", `user:${identifier}`, "invalid credentials", ip);
    return errorJson("invalid_credentials", "Invalid username or password.", 401);
  }
  if (user.suspended) return errorJson("suspended", "This account is suspended.", 403);

  const now = Date.now();
  const token = newToken();
  await db.query(
    `INSERT INTO mzpm_tokens (user_id, token_hash, prefix, name, kind, scopes, created_at) VALUES (?, ?, ?, ?, 'session', 'publish', ?)`,
    [user.id, tokenHash(token), tokenPrefix(token), "browser session", now],
  );
  await audit(db, user.username, "login", `user:${user.username}`, "session created", ip);
  const res = json({
    ok: true,
    token,
    username: user.username,
    email: user.email,
    email_verified: !!user.email_verified,
  });
  res.headers.append("set-cookie", sessionCookie(token));
  return res;
}

async function handleLogout(db, req, ip) {
  const auth = await requireAuth(db, req);
  await db.query(`UPDATE mzpm_tokens SET revoked = 1 WHERE id = ?`, [auth.tokenId]);
  await audit(db, auth.username, "logout", `user:${auth.username}`, "token revoked", ip);
  const res = json({ ok: true });
  res.headers.append("set-cookie", clearSessionCookie());
  return res;
}

async function handleAccountGet(db, req) {
  const auth = await requireAuth(db, req);
  const { rows } = await db.query(`SELECT id, username, email, email_verified, created_at, settings, role FROM mzpm_users WHERE id = ?`, [auth.userId]);
  const u = rows[0];
  if (!u) return errorJson("not_found", "Account not found.", 404);
  const pkgs = await db.query(
    `SELECT p.name, p.access, p.downloads, p.updated_at,
            (SELECT version FROM mzpm_versions v WHERE v.package_id = p.id ORDER BY published_at DESC LIMIT 1) AS latest
     FROM mzpm_packages p
     JOIN mzpm_owners o ON o.package_id = p.id AND o.user_id = ?
     ORDER BY p.name`,
    [auth.userId],
  );
  const tokens = await db.query(
    `SELECT id, prefix, name, kind, scopes, created_at, last_used, revoked FROM mzpm_tokens WHERE user_id = ? ORDER BY created_at DESC`,
    [auth.userId],
  );
  return json({
    username: u.username,
    email: u.email,
    email_verified: !!u.email_verified,
    created_at: new Date(u.created_at).toISOString(),
    settings: JSON.parse(u.settings || "{}"),
    role: u.role,
    packages: pkgs.rows.map((p) => ({ ...p, updated_at: new Date(p.updated_at).toISOString() })),
    tokens: tokens.rows.map((t) => ({
      id: t.id,
      prefix: t.prefix,
      name: t.name,
      kind: t.kind,
      scopes: String(t.scopes || "").split(",").filter(Boolean),
      created_at: new Date(t.created_at).toISOString(),
      last_used: t.last_used ? new Date(t.last_used).toISOString() : null,
      revoked: !!t.revoked,
    })),
  });
}

async function handleAccountPatch(db, req, ip) {
  const auth = await requireAuth(db, req);
  const body = await readJson(req);
  const { rows } = await db.query(`SELECT * FROM mzpm_users WHERE id = ?`, [auth.userId]);
  const user = rows[0];
  if (!user) return errorJson("not_found", "Account not found.", 404);

  const updates = {};
  const wantsEmail = body.email !== undefined && String(body.email).trim().toLowerCase() !== user.email;
  const wantsPassword = body.new_password !== undefined;
  // Validate formats BEFORE demanding credentials (so 422 wins over 403).
  if (wantsEmail) {
    const email = String(body.email).trim().toLowerCase();
    const eErr = validateEmail(email);
    if (eErr) return errorJson("invalid_email", eErr, 422);
    const dup = await db.query(`SELECT id FROM mzpm_users WHERE email = ? AND id != ?`, [email, user.id]);
    if (dup.rows.length) return errorJson("email_taken", "That email is already registered.", 409);
  }
  if (wantsPassword) {
    const pErr = validatePassword(String(body.new_password));
    if (pErr) return errorJson("invalid_password", pErr, 422);
  }
  if (wantsEmail || wantsPassword) {
    if (!verifyPassword(String(body.current_password || ""), user.password_hash)) {
      return errorJson("invalid_credentials", "Current password is required and must be correct.", 403);
    }
  }
  if (wantsEmail) {
    const email = String(body.email).trim().toLowerCase();
    updates.email = email;
    updates.email_verified = 0;
    const verifyToken = randomBytes(24).toString("hex");
    await db.query(`INSERT INTO mzpm_email_verify (token, user_id, expires, used) VALUES (?, ?, ?, 0)`, [verifyToken, user.id, Date.now() + 24 * 3600_000]);
    await maybeEmail(db, email, user.username, verifyToken);
    updates._verify_token = verifyToken;
  }
  if (wantsPassword) {
    updates.password_hash = hashPassword(String(body.new_password));
  }
  if (body.settings !== undefined) {
    if (typeof body.settings !== "object" || body.settings === null) return errorJson("bad_request", "settings must be an object.", 422);
    updates.settings = JSON.stringify(body.settings);
  }
  const keys = Object.keys(updates).filter((k) => !k.startsWith("_"));
  if (keys.length) {
    const sets = keys.map((k) => `${k} = ?`).join(", ");
    await db.query(`UPDATE mzpm_users SET ${sets} WHERE id = ?`, [...keys.map((k) => updates[k]), user.id]);
  }
  await audit(db, auth.username, "account_updated", `user:${auth.username}`, keys.join(","), ip);
  const out = { ok: true, updated: keys };
  if (updates._verify_token && !process.env.MZPM_EMAIL_API_URL) {
    out.email_verification = { verify_token: updates._verify_token, note: "Email delivery is not configured; use this token to verify." };
  }
  return json(out);
}

async function handleAccountDelete(db, req, ip) {
  const auth = await requireAuth(db, req);
  const body = await readJson(req);
  const { rows } = await db.query(`SELECT * FROM mzpm_users WHERE id = ?`, [auth.userId]);
  const user = rows[0];
  if (!user) return errorJson("not_found", "Account not found.", 404);
  if (!verifyPassword(String(body.password || ""), user.password_hash)) {
    return errorJson("invalid_credentials", "Password confirmation failed.", 403);
  }
  const anon = `deleted-user-${user.id}-${randomBytes(3).toString("hex")}`;
  await db.query(`UPDATE mzpm_users SET username = ?, email = ?, password_hash = ?, suspended = 1, email_verified = 0, settings = '{}' WHERE id = ?`,
    [anon, `deleted-${user.id}@invalid.mzpm`, hashPassword(randomBytes(24).toString("hex")), user.id]);
  await db.query(`UPDATE mzpm_tokens SET revoked = 1 WHERE user_id = ?`, [user.id]);
  await db.query(`DELETE FROM mzpm_owners WHERE user_id = ?`, [user.id]);
  await audit(db, anon, "account_deleted", `user:${anon}`, "account deleted (packages remain, ownership released)", ip);
  const res = json({ ok: true, note: "Account deleted. Published packages remain available; add new maintainers beforehand to keep publishing rights." });
  res.headers.append("set-cookie", clearSessionCookie());
  return res;
}

async function handleVerifyEmail(db, req, ip) {
  const body = await readJson(req);
  const token = String(body.token || "");
  if (!/^[0-9a-f]{48}$/.test(token)) return errorJson("invalid_token", "Verification token is malformed.", 422);
  const { rows } = await db.query(`SELECT * FROM mzpm_email_verify WHERE token = ?`, [token]);
  const row = rows[0];
  if (!row || row.used) return errorJson("invalid_token", "Unknown verification token.", 404);
  if (row.expires < Date.now()) return errorJson("expired", "This verification link has expired. Request a new one.", 410);
  await db.query(`UPDATE mzpm_email_verify SET used = 1 WHERE token = ?`, [token]);
  await db.query(`UPDATE mzpm_users SET email_verified = 1 WHERE id = ?`, [row.user_id]);
  const u = await db.query(`SELECT username FROM mzpm_users WHERE id = ?`, [row.user_id]);
  await audit(db, u.rows[0]?.username, "email_verified", `user:${u.rows[0]?.username}`, "", ip);
  return json({ ok: true, email_verified: true });
}

async function handleResendVerification(db, req, ip) {
  const auth = await requireAuth(db, req);
  if (auth.emailVerified) return json({ ok: true, email_verified: true });
  const rate = await checkRate(db, [["verify_send", 60 * 60_000, 5]], ip, auth.username);
  if (!rate.ok) return rateLimitResponse();
  const verifyToken = randomBytes(24).toString("hex");
  await db.query(`INSERT INTO mzpm_email_verify (token, user_id, expires, used) VALUES (?, ?, ?, 0)`, [verifyToken, auth.userId, Date.now() + 24 * 3600_000]);
  const sent = await maybeEmail(db, auth.email, auth.username, verifyToken);
  const out = { ok: true, sent };
  if (!sent) out.verify_token = verifyToken;
  return json(out);
}

async function handleTokensList(db, req) {
  const auth = await requireAuth(db, req);
  const { rows } = await db.query(
    `SELECT id, prefix, name, kind, scopes, created_at, last_used, revoked FROM mzpm_tokens WHERE user_id = ? ORDER BY created_at DESC`,
    [auth.userId],
  );
  return json({
    tokens: rows.map((t) => ({
      id: t.id, prefix: t.prefix, name: t.name, kind: t.kind, scopes: String(t.scopes).split(","),
      created_at: new Date(t.created_at).toISOString(), last_used: t.last_used ? new Date(t.last_used).toISOString() : null, revoked: !!t.revoked,
    })),
  });
}

async function handleTokensCreate(db, req, ip) {
  const auth = await requireAuth(db, req);
  const body = await readJson(req);
  const name = String(body.name || "api token").slice(0, 64);
  const token = newToken();
  await db.query(
    `INSERT INTO mzpm_tokens (user_id, token_hash, prefix, name, kind, scopes, created_at) VALUES (?, ?, ?, ?, 'api', ?, ?)`,
    [auth.userId, tokenHash(token), tokenPrefix(token), name, "publish", Date.now()],
  );
  await audit(db, auth.username, "token_created", `user:${auth.username}`, name, ip);
  return json({ ok: true, token, token_prefix: tokenPrefix(token), note: "Store this token now — it is shown only once." }, 201);
}

async function handleTokensRevoke(db, req, tokenId, ip) {
  const auth = await requireAuth(db, req);
  const id = Number(tokenId);
  if (!Number.isInteger(id)) return errorJson("bad_request", "token id must be an integer.", 422);
  const { rows } = await db.query(`SELECT id, user_id FROM mzpm_tokens WHERE id = ?`, [id]);
  if (!rows.length || rows[0].user_id !== auth.userId) return errorJson("not_found", "Token not found.", 404);
  await db.query(`UPDATE mzpm_tokens SET revoked = 1 WHERE id = ?`, [id]);
  await audit(db, auth.username, "token_revoked", `user:${auth.username}`, `token:${id}`, ip);
  return json({ ok: true });
}

async function handleUserAudit(db, req) {
  const auth = await requireAuth(db, req);
  const { rows } = await db.query(
    `SELECT action, target, detail, created_at FROM mzpm_audit WHERE actor = ? ORDER BY created_at DESC LIMIT 100`,
    [auth.username],
  );
  return json({ events: rows.map((r) => ({ ...r, created_at: new Date(r.created_at).toISOString() })) });
}

// ------------------------------------------------------------- package routes

async function handlePublish(db, storage, req, name, url, ip) {
  const auth = await requireAuth(db, req);
  if (!auth.scopes.includes("publish")) return errorJson("forbidden", "This token cannot publish.", 403);
  const rate = await checkRate(db, LIMITS_PUBLISH, ip, auth.username);
  if (!rate.ok) return rateLimitResponse();

  const nameErr = validatePkgName(name);
  if (nameErr) return errorJson("invalid_name", nameErr, 422);
  const buf = await readBody(req, 5 * 1024 * 1024);
  if (!buf.length) return errorJson("bad_request", "Empty publish request — send the .mzpkg archive as the request body.", 422);
  if (sha256Hex(buf) !== (req.headers.get("x-content-sha256") || "").toLowerCase() && req.headers.get("x-content-sha256")) {
    return errorJson("checksum_mismatch", "Upload checksum mismatch — retry the upload.", 400);
  }
  const meta = {
    tag: url.searchParams.get("tag") || "",
    access: url.searchParams.get("access") || "",
  };
  const result = await publishPackage(db, storage, auth, name, buf, meta);
  await audit(db, auth.username, "publish", `pkg:${name}`, `version ${result.version} (${result.access})`, ip);
  return json(result, 201);
}

async function pkgMetadata(db, name, auth) {
  const pkg = await getPackage(db, name);
  if (!pkg) return null;
  void 0;
  if (!(await canRead(db, pkg, auth))) {
    throw new HttpError("not_found", "Package not found.", 404); // private packages are hidden
  }
  const versions = await db.query(
    `SELECT version, tag, sha256, size, downloads, yanked, published_at, manifest FROM mzpm_versions WHERE package_id = ? ORDER BY published_at DESC`,
    [pkg.id],
  );
  const owners = await getOwners(db, pkg.id);
  const { rows: pub } = await db.query(`SELECT username FROM mzpm_users WHERE id = ?`, [pkg.publisher_id]);
  const downloads30 = await db.query(
    `SELECT COALESCE(SUM(count), 0) AS n FROM mzpm_downloads WHERE package_id = ? AND day >= ?`,
    [pkg.id, new Date(Date.now() - 30 * 86400_000).toISOString().slice(0, 10)],
  );
  const manifest = versions.rows[0] ? JSON.parse(versions.rows[0].manifest) : {};
  return {
    name: pkg.name,
    description: pkg.description,
    license: pkg.license,
    repository: pkg.repo,
    access: pkg.access,
    deprecated: pkg.deprecated,
    publisher: pub[0]?.username || "unknown",
    created_at: new Date(pkg.created_at).toISOString(),
    updated_at: new Date(pkg.updated_at).toISOString(),
    downloads: { total: pkg.downloads, last_30_days: downloads30.rows[0].n },
    latest: versions.rows[0] ? {
      version: versions.rows[0].version,
      tag: versions.rows[0].tag,
      sha256: versions.rows[0].sha256,
      size: versions.rows[0].size,
      published_at: new Date(versions.rows[0].published_at).toISOString(),
      dependencies: manifest.dependencies || {},
      platforms: manifest.platforms || ["any"],
      runtime: manifest.runtime || {},
    } : null,
    versions: versions.rows.map((v) => {
      const m = JSON.parse(v.manifest);
      return {
        version: v.version, tag: v.tag, sha256: v.sha256, size: v.size,
        downloads: v.downloads, yanked: !!v.yanked,
        published_at: new Date(v.published_at).toISOString(),
        dependencies: m.dependencies || {},
        platforms: m.platforms || ["any"],
      };
    }),
    owners: owners.map((o) => ({ username: o.username, role: o.role })),
    install: `mzpm install ${name}`,
  };
}

// ------------------------------------------------------------- router

export async function createRegistryService({ connect }) {
  let dbPromise = null;
  let schemaPromise = null;
  const getDb = async () => {
    if (!dbPromise) dbPromise = openDb(connect);
    return dbPromise;
  };
  const ready = async () => {
    const db = await getDb();
    if (!schemaPromise) schemaPromise = ensureSchema(db);
    await schemaPromise;
    return db;
  };

  async function handle(req, ctx = {}) {
    const ip = ctx.ip || clientIp(req);
    const url = new URL(req.url);
    let path = url.pathname.replace(/\/+$/, "") || "/";
    // Normalize every mount form to the canonical /mzpm/api/* shape:
    //  - direct function invoke: /.netlify/functions/mzpm-api/...
    //  - netlify.toml rewrite (function-name form): /mzpm-api/...
    if (path.startsWith("/.netlify/functions/mzpm-api")) path = path.replace(/^\/\.netlify\/functions\/mzpm-api/, "").replace(/\/+$/, "") || "/";
    else if (path.startsWith("/mzpm-api") && !path.startsWith("/mzpm/api")) path = path.replace(/^\/mzpm-api/, "").replace(/\/+$/, "") || "/";
    const method = req.method.toUpperCase();

    const gen = await checkRate(await ready(), LIMITS_GENERAL, ip).catch(() => ({ ok: true }));
    if (!gen.ok) return rateLimitResponse();

    let db;
    try {
      db = await ready();
    } catch (e) {
      return withHeaders(json({ status: "degraded", service: "mzpm-cloud", nxdb: "unreachable", error: String(e && e.message || e) }, 503));
    }

    try {
      const auth = await authenticate(db, req).catch(() => null);
      const seg = path === "/" ? [] : path.split("/").filter(Boolean);
      // after rewrite: /mzpm/api/v1/... → seg = [mzpm, api, v1, ...]
      const rel = seg[0] === "mzpm" ? seg.slice(2) : seg; // strip "mzpm" + "api"

      // ---- health & registry info (no auth)
      if (rel[0] === "health" && method === "GET") {
        return withHeaders(json({ status: "ok", service: "mzpm-cloud", version: "1.0.0", nxdb: "connected", signing: { key_id: keyId(), algorithm: "ed25519" } }));
      }
      if (rel[0] === "v1" && rel[1] === "registry" && method === "GET") {
        return withHeaders(json({
          name: "mzpm Cloud",
          official: true,
          url: "https://cbmozhi.netlify.app/mzpm",
          api: "v1",
          website: "https://cbmozhi.netlify.app/mzpm",
          signing: { key_id: keyId(), algorithm: "ed25519-sha256", public_key: publicKeyPem() },
          limits: { max_artifact_bytes: 5 * 1024 * 1024 - 64 * 1024, max_files: 4096 },
          tags: [...RELEASE_TAGS],
        }));
      }
      if (rel[0] === "v1" && rel[1] === "stats" && method === "GET") {
        return withHeaders(json(await registryStats(db)));
      }
      if (rel[0] === "v1" && rel[1] === "search" && method === "GET") {
        const q = (url.searchParams.get("q") || "").slice(0, 120);
        const limit = Math.min(Number(url.searchParams.get("limit")) || 25, 100);
        const offset = Math.max(Number(url.searchParams.get("offset")) || 0, 0);
        const { total, rows } = await searchPackages(db, q, limit, offset);
        return withHeaders(json({ query: q, total, results: rows.map((r) => ({
          name: r.name, description: r.description, version: r.version,
          publisher: r.publisher, downloads: r.downloads, access: r.access,
          published_at: r.published_at ? new Date(r.published_at).toISOString() : null,
        })) }));
      }
      if (rel[0] === "v1" && rel[1] === "packages" && rel.length === 2 && method === "GET") {
        const sort = url.searchParams.get("sort") || "popular";
        const limit = Math.min(Number(url.searchParams.get("limit")) || 25, 100);
        const offset = Math.max(Number(url.searchParams.get("offset")) || 0, 0);
        const order = sort === "recent" ? "p.updated_at DESC" : sort === "new" ? "p.created_at DESC" : "p.downloads DESC";
        const { rows } = await db.query(
          `SELECT p.id, p.name, p.description, p.downloads, p.created_at, p.updated_at,
                  (SELECT version FROM mzpm_versions v WHERE v.package_id = p.id AND v.yanked = 0 ORDER BY CASE v.tag WHEN 'latest' THEN 0 ELSE 1 END, v.published_at DESC LIMIT 1) AS version,
                  (SELECT username FROM mzpm_users u WHERE u.id = p.publisher_id) AS publisher
           FROM mzpm_packages p WHERE p.access = 'public'
           ORDER BY ${order} LIMIT ? OFFSET ?`,
          [limit, offset],
        );
        return withHeaders(json({ packages: rows.map((r) => ({ ...r, created_at: new Date(r.created_at).toISOString(), updated_at: new Date(r.updated_at).toISOString() })) }));
      }
      if (rel[0] === "v1" && rel[1] === "name-available" && method === "GET") {
        const name = url.searchParams.get("name") || "";
        const err = validatePkgName(name);
        if (err) return withHeaders(json({ name, available: false, reason: err }));
        const pkg = await getPackage(db, name);
        return withHeaders(json({ name, available: !pkg, reason: pkg ? "name already registered" : null }));
      }
      if (rel[0] === "v1" && rel[1] === "users" && rel.length === 3 && method === "GET") {
        const username = rel[2].toLowerCase();
        const { rows } = await db.query(`SELECT id, username, created_at FROM mzpm_users WHERE username = ? AND suspended = 0`, [username]);
        const u = rows[0];
        if (!u) return withHeaders(errorJson("not_found", "No such publisher.", 404));
        const pkgs = await db.query(
          `SELECT p.name, p.description, p.downloads,
                  (SELECT version FROM mzpm_versions v WHERE v.package_id = p.id AND v.yanked = 0 ORDER BY CASE v.tag WHEN 'latest' THEN 0 ELSE 1 END, v.published_at DESC LIMIT 1) AS version
           FROM mzpm_packages p JOIN mzpm_owners o ON o.package_id = p.id AND o.user_id = ?
           WHERE p.access = 'public' ORDER BY p.downloads DESC`,
          [u.id],
        );
        return withHeaders(json({
          username: u.username,
          created_at: new Date(u.created_at).toISOString(),
          packages: pkgs.rows.map((p) => ({ ...p, url: `https://cbmozhi.netlify.app/mzpm/packages/${encodeURIComponent(p.name)}` })),
          packages_count: pkgs.rows.length,
          total_downloads: pkgs.rows.reduce((a, b) => a + (b.downloads || 0), 0),
        }));
      }

      // ---- package metadata / downloads
      if (rel[0] === "v1" && rel[1] === "packages" && rel.length >= 3) {
        let name = rel[2];
        let sub = rel[3];
        let targetSegment = null; // extra path segment after sub (owner name / version)
        if (name.startsWith("@")) {
          // scoped name occupies two segments: /packages/@scope/name/sub...
          if (rel.length < 4) return withHeaders(errorJson("invalid_name", "Scoped package path missing a name segment.", 422));
          name = rel[2] + "/" + rel[3];
          sub = rel[4];
          targetSegment = rel[5];
        } else {
          targetSegment = rel[4];
        }

        if (!sub && method === "GET") {
          const meta = await pkgMetadata(db, name, auth);
          if (!meta) return withHeaders(errorJson("not_found", `Package '${name}' does not exist on this registry.`, 404));
          return withHeaders(json(meta));
        }
        if (sub === "versions" && method === "GET") {
          const pkg = await getPackage(db, name);
          if (!pkg) return withHeaders(errorJson("not_found", "Package not found.", 404));
          if (!(await canRead(db, pkg, auth))) return withHeaders(errorJson("not_found", "Package not found.", 404));
          const { rows } = await db.query(
            `SELECT version, tag, sha256, size, downloads, yanked, published_at, manifest FROM mzpm_versions WHERE package_id = ? ORDER BY published_at DESC`,
            [pkg.id],
          );
          return withHeaders(json({ name, versions: rows.map((v) => {
            const m = JSON.parse(v.manifest);
            return { version: v.version, tag: v.tag, sha256: v.sha256, size: v.size, downloads: v.downloads, yanked: !!v.yanked, published_at: new Date(v.published_at).toISOString(), dependencies: m.dependencies || {}, platforms: m.platforms || ["any"] };
          }) }));
        }
        if (sub === "readme" && method === "GET") {
          const pkg = await getPackage(db, name);
          if (!pkg) return withHeaders(errorJson("not_found", "Package not found.", 404));
          if (!(await canRead(db, pkg, auth))) return withHeaders(errorJson("not_found", "Package not found.", 404));
          const v = await latestVersion(db, pkg);
          return new Response(v ? v.readme || "" : "", { status: 200, headers: { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store" } });
        }
        if (sub === "owners" && method === "GET") {
          const pkg = await getPackage(db, name);
          if (!pkg) return withHeaders(errorJson("not_found", "Package not found.", 404));
          if (!(await canRead(db, pkg, auth))) return withHeaders(errorJson("not_found", "Package not found.", 404));
          const owners = await getOwners(db, pkg.id);
          return withHeaders(json({ name, owners: owners.map((o) => ({ username: o.username, role: o.role, added_at: new Date(o.added_at).toISOString() })) }));
        }
        if (sub === "owners" && (method === "POST" || method === "DELETE")) {
          const acting = await requireAuth(db, req);
          const pkg = await getPackage(db, name);
          if (!pkg) return withHeaders(errorJson("not_found", "Package not found.", 404));
          await requireRole(db, pkg.id, acting.userId, "owner");
          // Owner add/remove supports BOTH forms: /owners/:username and
          // POST /owners with {username, role} in the body (CLI-friendly).
          let body = {};
          try { body = await readJson(req); } catch { body = {}; }
          let targetUsername = targetSegment || (method === "POST" ? String(body.username || "") : "");
          if (!targetUsername) return withHeaders(errorJson("bad_request", "Owner username required (path or body).", 422));
          targetUsername = String(targetUsername).toLowerCase();
          const { rows: target } = await db.query(`SELECT id, username FROM mzpm_users WHERE username = ? AND suspended = 0`, [targetUsername]);
          if (!target.length) return withHeaders(errorJson("not_found", `No publisher named '${targetUsername}'.`, 404));
          if (method === "POST") {
            const role = String(body.role || "collaborator");
            if (!ROLES.includes(role)) return withHeaders(errorJson("invalid_role", `role must be one of ${ROLES.join(", ")}.`, 422));
            if (role === "owner" && String(body.confirm_transfer || "") !== "yes") {
              return withHeaders(errorJson("confirmation_required", "Adding another OWNER transfers control. Send confirm_transfer: 'yes' to confirm.", 422));
            }
            await db.query(
              `INSERT INTO mzpm_owners (package_id, user_id, role, added_at, added_by) VALUES (?, ?, ?, ?, ?)
               ON CONFLICT(package_id, user_id) DO UPDATE SET role = excluded.role, added_at = excluded.added_at, added_by = excluded.added_by`,
              [pkg.id, target[0].id, role, Date.now(), acting.userId],
            );
            // Hold the 201 until the new role is READABLE.
            await eventualRead(async () => {
              const { rows } = await db.query(`SELECT role FROM mzpm_owners WHERE package_id = ? AND user_id = ?`, [pkg.id, target[0].id]);
              return (rows[0] && rows[0].role === role) ? true : null;
            }, { attempts: 8, delayMs: 250 }).catch(() => {});
            await audit(db, acting.username, "owner_added", `pkg:${name}`, `${targetUsername} → ${role}`, ip);
            return withHeaders(json({ ok: true, owner: targetUsername, role }, 201));
          }
          const owners = await getOwners(db, pkg.id);
          const targetOwner = owners.find((o) => o.user_id === target[0].id);
          if (!targetOwner) return withHeaders(errorJson("not_found", "That user is not an owner.", 404));
          if (targetOwner.role === "owner" && owners.filter((o) => o.role === "owner").length === 1) {
            return withHeaders(errorJson("last_owner", "Cannot remove the last owner of a package.", 409));
          }
          await db.query(`DELETE FROM mzpm_owners WHERE package_id = ? AND user_id = ?`, [pkg.id, target[0].id]);
          // Hold the 200 until the removal is READABLE, so a publisher who
          // immediately tries a new version is correctly rejected.
          await eventualRead(async () => {
            const { rows } = await db.query(`SELECT user_id FROM mzpm_owners WHERE package_id = ? AND user_id = ?`, [pkg.id, target[0].id]);
            return rows.length === 0 ? true : null;
          }, { attempts: 8, delayMs: 250 }).catch(() => {});
          await audit(db, acting.username, "owner_removed", `pkg:${name}`, targetUsername, ip);
          return withHeaders(json({ ok: true, removed: targetUsername }));
        }
        if (sub === "owners" && method === "DELETE" && !targetSegment) {
          return withHeaders(errorJson("bad_request", "DELETE requires /owners/:username.", 422));
        }

        if (sub === "versions" && targetSegment && method === "DELETE") {
          const acting = await requireAuth(db, req);
          const pkg = await getPackage(db, name);
          if (!pkg) return withHeaders(errorJson("not_found", "Package not found.", 404));
          await requireRole(db, pkg.id, acting.userId, "maintainer");
          const version = targetSegment;
          const { rows } = await db.query(`SELECT id, yanked FROM mzpm_versions WHERE package_id = ? AND version = ?`, [pkg.id, version]);
          if (!rows.length) return withHeaders(errorJson("not_found", `Version ${version} not found.`, 404));
          if (rows[0].yanked) return withHeaders(json({ ok: true, already_yanked: true }));
          await db.query(`UPDATE mzpm_versions SET yanked = 1 WHERE id = ?`, [rows[0].id]);
          await audit(db, acting.username, "yank", `pkg:${name}`, `version ${version} yanked`, ip);
          return withHeaders(json({ ok: true, yanked: version, note: "Version yanked: no longer served by default. Published versions are never silently rewritten." }));
        }
        if (sub === "publish" && method === "POST") {
          return await handlePublish(db, getStorage(), req, name, url, ip);
        }
        if (sub === "deprecate" && method === "POST") {
          const acting = await requireAuth(db, req);
          const pkg = await getPackage(db, name);
          if (!pkg) return withHeaders(errorJson("not_found", "Package not found.", 404));
          await requireRole(db, pkg.id, acting.userId, "maintainer");
          const body = await readJson(req);
          const message = String(body.message || "").slice(0, 300);
          await db.query(`UPDATE mzpm_packages SET deprecated = ?, updated_at = ? WHERE id = ?`, [message || null, Date.now(), pkg.id]);
          await audit(db, acting.username, "deprecate", `pkg:${name}`, message, ip);
          return withHeaders(json({ ok: true, deprecated: message ? true : false, message }));
        }
        return withHeaders(errorJson("not_found", `No route for ${method} ${path}`, 404));
      }

      // ---- downloads: /v1/download/:name/:version(/signature)
      if (rel[0] === "v1" && rel[1] === "download" && rel.length >= 4) {
        let name = rel[2];
        let version = rel[3];
        let wantSignature = false;
        if (name.startsWith("@")) {
          if (rel.length < 5) return withHeaders(errorJson("invalid_name", "Scoped package path missing a name segment.", 422));
          name = rel[2] + "/" + rel[3];
          version = rel[4];
          wantSignature = rel[5] === "signature";
        } else {
          wantSignature = rel[4] === "signature";
        }
        const pkg = await getPackage(db, name);
        if (!pkg) return withHeaders(errorJson("not_found", `Package '${name}' does not exist.`, 404));
        if (!(await canRead(db, pkg, auth))) return withHeaders(errorJson("not_found", "Package not found.", 404));
        let row;
        if (version === "latest" || version === "") {
          row = await latestVersion(db, pkg);
          if (!row) return withHeaders(errorJson("not_found", "No installable version.", 404));
        } else {
          const { rows } = await db.query(`SELECT * FROM mzpm_versions WHERE package_id = ? AND version = ?`, [pkg.id, version]);
          row = rows[0];
          if (!row) return withHeaders(errorJson("not_found", `Version ${version} not found.`, 404));
        }
        if (wantSignature) {
          const prov = JSON.parse(row.provenance || "{}");
          const descriptor = prov.descriptor || {
            name, version: row.version, sha256: row.sha256, size: row.size,
            publisher: pkg.publisher_id === null ? "" : String(pkg.publisher_id), key_id: row.key_id, timestamp: row.published_at,
          };
          return withHeaders(json({
            descriptor,
            canonical: canonicalDescriptor(descriptor),
            signature: row.signature,
            key_id: row.key_id,
            algorithm: "ed25519",
            public_key: publicKeyPem(),
            provenance: prov,
          }));
        }
        const blob = await getStorage().download(row.object_id);
        const buf = Buffer.isBuffer(blob) ? blob : Buffer.from(await blob.arrayBuffer?.() ?? blob);
        if (sha256Hex(buf) !== row.sha256) {
          return withHeaders(errorJson("integrity", "Stored artifact failed integrity verification.", 500));
        }
        await recordDownload(db, pkg.id, row.version);
        return new Response(buf, {
          status: 200,
          headers: {
            "content-type": "application/gzip",
            "content-disposition": `attachment; filename="${name.replace("/", "-")}-${row.version}.mzpkg"`,
            "x-artifact-sha256": row.sha256,
            "x-artifact-signature-key": row.key_id,
            "cache-control": "no-store",
          },
        });
      }

      // ---- account routes
      if (rel[0] === "v1" && (rel[1] === "account" || rel[1] === "account/verify-email")) {
        if (rel[1] === "register" || rel[1] === "login") { /* unreachable; kept below */ }
        if (rel.length === 2 && method === "GET") return withHeaders(await handleAccountGet(db, req));
        if (rel.length === 2 && method === "PATCH") return withHeaders(await handleAccountPatch(db, req, ip));
        if (rel.length === 2 && method === "DELETE") return withHeaders(await handleAccountDelete(db, req, ip));
        if (rel[2] === "verify-email" && method === "POST") return withHeaders(await handleVerifyEmail(db, req, ip));
        if (rel[2] === "verify-email" && rel[3] === "send" && method === "POST") return withHeaders(await handleResendVerification(db, req, ip));
        if (rel[2] === "tokens" && method === "GET") return withHeaders(await handleTokensList(db, req));
        if (rel[2] === "tokens" && method === "POST") return withHeaders(await handleTokensCreate(db, req, ip));
        if (rel[2] === "tokens" && rel[3] && method === "DELETE") return withHeaders(await handleTokensRevoke(db, req, rel[3], ip));
        if (rel[2] === "audit" && method === "GET") return withHeaders(await handleUserAudit(db, req));
        return withHeaders(errorJson("not_found", `No account route for ${method} ${path}`, 404));
      }

      // ---- register / login / logout (top-level v1)
      if (rel[0] === "v1" && rel[1] === "register" && method === "POST") {
        return withHeaders(await handleRegister(db, req, url, ip));
      }
      if (rel[0] === "v1" && rel[1] === "login" && method === "POST") {
        return withHeaders(await handleLogin(db, req, url, ip));
      }
      if (rel[0] === "v1" && rel[1] === "logout" && method === "POST") {
        return withHeaders(await handleLogout(db, req, ip));
      }

      return withHeaders(errorJson("not_found", `No route for ${method} ${path}`, 404));
    } catch (e) {
      if (e instanceof HttpError) {
        return withHeaders(errorJson(e.code || "error", e.message, e.status || 400));
      }
      const status = e && e.status ? e.status : 500;
      return withHeaders(json({ error: e && e.code ? e.code : "internal", message: String(e && e.message || e) }, status));
    }
  }

  let storageSingleton = null;
  function getStorage() {
    if (!storageSingleton) {
      storageSingleton = {
        async upload(opts) { return (await getDb()).storage.upload(opts); },
        async download(id) { return (await getDb()).storage.download(id); },
        async delete(id) { return (await getDb()).storage.delete(id); },
      };
    }
    return storageSingleton;
  }

  return { handle };
}

export const config = {
  path: "/mzpm/api/*",
};

// createRegistryService is async — keep the promise and await it per request.
// (Calling .handle on the promise itself was the production 404/500 bug.)
const servicePromise = createRegistryService({
  connect: (opts) => import("nxmirror-db").then((Nx) => Nx.connect(opts)),
});

export default async (req, ctx) => {
  let service;
  try {
    service = await servicePromise;
  } catch (err) {
    // Startup failure (backend unreachable/quota/config) — degrade with a
    // clean machine-readable error instead of an opaque platform 502.
    return Response.json(
      {
        error: "backend_unavailable",
        message:
          "The registry backend is temporarily unavailable — try again in a moment.",
      },
      { status: 503, headers: { "cache-control": "no-store" } },
    );
  }
  const ip = req.headers.get("x-nf-client-connection-ip") || (ctx && ctx.ip) || "0.0.0.0";
  try {
    return await service.handle(req, { ip });
  } catch (err) {
    const status = err && err.status;
    const code = String(err && err.code || "");
    console.error(JSON.stringify({ event: "mzpm_api_error", status, code, message: String(err && err.message || err) }));
    if (status === 503 || status === 502 || code.includes("request_failed") || code.includes("usage")) {
      // Backend outage / quota exhaustion — machine-readable degradation.
      return Response.json(
        {
          error: "backend_unavailable",
          message:
            "The registry backend is temporarily unavailable — try again in a moment.",
        },
        { status: 503, headers: { "cache-control": "no-store" } },
      );
    }
    return Response.json(
      { error: "internal", message: "Registry request failed." },
      { status: 500, headers: { "cache-control": "no-store" } },
    );
  }
};
