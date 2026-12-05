// mzpm Cloud — authentication core.
// Passwords: scrypt (N=16384, r=8, p=1), 32-byte salt, 64-byte key.
// Tokens: 32 random bytes, shown once as `mzp_<hex>`; only the SHA-256 hash
// is stored. Session tokens (browser) and API tokens (CLI) share this table.
import { scryptSync, randomBytes, timingSafeEqual, createHash } from "node:crypto";

export const USERNAME_RE = /^[a-z0-9](?:[a-z0-9_-]{1,37}[a-z0-9])$|^[a-z0-9]{2}$/;
export const EMAIL_RE = /^[^\s@]{1,64}@[^\s@]{1,190}\.[^\s@]{2,}$/;
export const RESERVED_NAMES = new Set([
  "admin", "administrator", "api", "mzpm", "mpm", "mozhi", "root", "support",
  "security", "official", "registry", "npm", "team", "staff", "help", "www",
  "null", "undefined", "system", "cloud", "docs", "dashboard", "settings",
  "login", "register", "logout", "account", "user", "users", "packages",
  "search", "publish", "profile", "assets", "static", "mail", "email",
]);

export function validateUsername(u) {
  if (typeof u !== "string") return "username must be a string";
  const s = u.toLowerCase();
  if (s !== u) return "username must be lowercase";
  if (s.length < 2 || s.length > 39) return "username must be 2-39 characters";
  if (!USERNAME_RE.test(s)) return "username may only contain a-z, 0-9, '-' and '_'";
  if (RESERVED_NAMES.has(s)) return "that username is reserved";
  return null;
}

export function validateEmail(e) {
  if (typeof e !== "string" || e.length > 254 || !EMAIL_RE.test(e)) return "invalid email address";
  return null;
}

export function validatePassword(p) {
  if (typeof p !== "string" || p.length < 8) return "password must be at least 8 characters";
  if (p.length > 512) return "password too long";
  if (!/[a-zA-Z]/.test(p) || !/[0-9]/.test(p)) return "password must contain letters and digits";
  return null;
}

export function hashPassword(password) {
  const salt = randomBytes(32);
  const N = 16384, r = 8, p = 1;
  const key = scryptSync(password, salt, 64, { N, r, p });
  return `s1$${N}$${r}$${p}$${salt.toString("base64")}$${key.toString("base64")}`;
}

export function verifyPassword(password, stored) {
  try {
    const [v, N, r, p, saltB64, keyB64] = String(stored).split("$");
    if (v !== "s1") return false;
    const salt = Buffer.from(saltB64, "base64");
    const expected = Buffer.from(keyB64, "base64");
    const actual = scryptSync(password, salt, expected.length, { N: +N, r: +r, p: +p });
    return timingSafeEqual(actual, expected);
  } catch {
    return false;
  }
}

export function newToken() {
  const raw = "mzp_" + randomBytes(32).toString("hex");
  return raw;
}

export function tokenHash(raw) {
  return createHash("sha256").update(String(raw)).digest("hex");
}

export function tokenPrefix(raw) {
  return String(raw).slice(0, 8);
}

// ----------------------------------------------------------------- sessions
export const SESSION_COOKIE = "mzpm_session";

export function sessionCookie(token, maxAgeSec = 60 * 60 * 24 * 30) {
  const secure = process.env.NETLIFY === "true" || process.env.CONTEXT === "production";
  const attrs = [
    `${SESSION_COOKIE}=${token}`,
    "Path=/",
    "HttpOnly",
    "SameSite=Lax",
    `Max-Age=${maxAgeSec}`,
  ];
  if (secure) attrs.push("Secure");
  return attrs.join("; ");
}

export function clearSessionCookie() {
  return `${SESSION_COOKIE}=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0`;
}

// ----------------------------------------------------------------- rate limit
export function rateLimitHit(db, key, windowMs, max) {
  const now = Date.now();
  return db
    .query(`SELECT hits, expires FROM mzpm_rate WHERE key = ?`, [key])
    .then(({ rows }) => {
      const row = rows[0];
      if (row && row.expires > now) {
        if (row.hits + 1 > max) return false;
        return db
          .query(`UPDATE mzpm_rate SET hits = hits + 1 WHERE key = ?`, [key])
          .then(() => true);
      }
      return db
        .query(
          `INSERT INTO mzpm_rate (key, hits, expires) VALUES (?, ?, ?)
           ON CONFLICT(key) DO UPDATE SET hits = 1, expires = excluded.expires`,
          [key, 1, now + windowMs],
        )
        .then(() => true);
    });
}

export function rateLimitResponse() {
  return new Response(
    JSON.stringify({ error: "rate_limited", message: "Too many requests. Slow down and try again later." }),
    { status: 429, headers: { "content-type": "application/json; charset=utf-8", "retry-after": "60" } },
  );
}

export async function checkRate(db, buckets, ip, extraKey) {
  // Local-dev/test convenience only: the local dev server may disable the
  // persisted rate limiter so repeated E2E runs from 127.0.0.1 are possible.
  // Production deployments never set MZPM_RATE_DISABLED.
  if (process.env.MZPM_RATE_DISABLED === "1") return { ok: true };
  for (const [name, windowMs, max] of buckets) {
    const key = `${name}:${extraKey || ip}`;
    if (!(await rateLimitHit(db, key, windowMs, max))) return { ok: false, key };
  }
  return { ok: true };
}

// ----------------------------------------------------------------- tokens
export async function authenticate(db, req) {
  // 1. Authorization: Bearer mzp_... (CLI)
  // 2. mzpm_session cookie (browser)
  let raw = null;
  const auth = req.headers.get("authorization") || "";
  const m = /^Bearer\s+(\S+)$/i.exec(auth);
  if (m) raw = m[1];
  if (!raw) {
    const cookies = req.headers.get("cookie") || "";
    const cm = new RegExp(`(?:^|;\\s*)${SESSION_COOKIE}=([^;]+)`).exec(cookies);
    if (cm) raw = cm[1];
  }
  if (!raw) return null;

  const th = tokenHash(raw);
  const { rows } = await db.query(
    `SELECT t.id, t.user_id, t.kind, t.scopes, t.expires_at, t.revoked,
            u.username, u.email, u.email_verified, u.role, u.suspended
     FROM mzpm_tokens t JOIN mzpm_users u ON u.id = t.user_id
     WHERE t.token_hash = ?`,
    [th],
  );
  const row = rows[0];
  if (!row) return null;
  if (row.revoked) return null;
  if (row.expires_at && row.expires_at < Date.now()) return null;
  if (row.suspended) return null;
  // touch last_used (best effort)
  db.query(`UPDATE mzpm_tokens SET last_used = ? WHERE id = ?`, [Date.now(), row.id]).catch(() => {});
  return {
    userId: row.user_id,
    username: row.username,
    email: row.email,
    emailVerified: !!row.email_verified,
    role: row.role,
    kind: row.kind,
    scopes: String(row.scopes || "").split(",").filter(Boolean),
    tokenId: row.id,
  };
}

export async function requireAuth(db, req) {
  const auth = await authenticate(db, req);
  if (!auth) {
    throw Object.assign(new Error("authentication required"), { status: 401, code: "unauthorized" });
  }
  return auth;
}

export function json(data, status = 200, headers = {}) {
  return new Response(JSON.stringify(data), {
    status,
    headers: { "content-type": "application/json; charset=utf-8", ...headers },
  });
}

export function errorJson(code, message, status = 400) {
  return json({ error: code, message }, status);
}

export class HttpError extends Error {
  constructor(code, message, status) {
    super(message);
    this.code = code;
    this.status = status;
  }
}
