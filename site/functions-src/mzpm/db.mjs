// mzpm Cloud — NxDB schema + connection management.
// The database is strictly backend-private; browsers and CLI clients only
// ever talk to the registry API.
import { createHash } from "node:crypto";

export const SCHEMA_SQL = `
CREATE TABLE IF NOT EXISTS mzpm_users (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  username TEXT UNIQUE NOT NULL,
  email TEXT UNIQUE NOT NULL,
  password_hash TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  email_verified INTEGER DEFAULT 0,
  role TEXT DEFAULT 'user',
  suspended INTEGER DEFAULT 0,
  settings TEXT DEFAULT '{}'
);
CREATE TABLE IF NOT EXISTS mzpm_email_verify (
  token TEXT PRIMARY KEY,
  user_id INTEGER NOT NULL,
  expires INTEGER NOT NULL,
  used INTEGER DEFAULT 0
);
CREATE TABLE IF NOT EXISTS mzpm_tokens (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  user_id INTEGER NOT NULL,
  token_hash TEXT UNIQUE NOT NULL,
  prefix TEXT NOT NULL,
  name TEXT DEFAULT '',
  kind TEXT DEFAULT 'api',
  scopes TEXT DEFAULT 'publish',
  created_at INTEGER NOT NULL,
  last_used INTEGER,
  revoked INTEGER DEFAULT 0,
  expires_at INTEGER
);
CREATE TABLE IF NOT EXISTS mzpm_packages (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  name TEXT UNIQUE NOT NULL,
  publisher_id INTEGER,
  description TEXT DEFAULT '',
  license TEXT DEFAULT '',
  repo TEXT DEFAULT '',
  readme TEXT DEFAULT '',
  access TEXT DEFAULT 'public',
  deprecated TEXT,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL,
  downloads INTEGER DEFAULT 0
);
CREATE TABLE IF NOT EXISTS mzpm_versions (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  package_id INTEGER NOT NULL,
  version TEXT NOT NULL,
  tag TEXT DEFAULT 'latest',
  manifest TEXT NOT NULL,
  readme TEXT DEFAULT '',
  sha256 TEXT NOT NULL,
  signature TEXT NOT NULL,
  key_id TEXT NOT NULL,
  provenance TEXT DEFAULT '{}',
  size INTEGER NOT NULL,
  object_id TEXT NOT NULL,
  downloads INTEGER DEFAULT 0,
  yanked INTEGER DEFAULT 0,
  published_at INTEGER NOT NULL,
  UNIQUE(package_id, version)
);
CREATE TABLE IF NOT EXISTS mzpm_owners (
  package_id INTEGER NOT NULL,
  user_id INTEGER NOT NULL,
  role TEXT NOT NULL,
  added_at INTEGER NOT NULL,
  added_by INTEGER,
  PRIMARY KEY (package_id, user_id)
);
CREATE TABLE IF NOT EXISTS mzpm_audit (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  actor TEXT,
  action TEXT NOT NULL,
  target TEXT,
  detail TEXT DEFAULT '',
  ip TEXT DEFAULT '',
  created_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS mzpm_downloads (
  day TEXT NOT NULL,
  package_id INTEGER NOT NULL,
  version TEXT NOT NULL,
  count INTEGER DEFAULT 0,
  PRIMARY KEY (day, package_id, version)
);
CREATE TABLE IF NOT EXISTS mzpm_rate (
  key TEXT PRIMARY KEY,
  hits INTEGER DEFAULT 0,
  expires INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_mzpm_versions_pkg ON mzpm_versions(package_id);
CREATE INDEX IF NOT EXISTS idx_mzpm_owners_user ON mzpm_owners(user_id);
CREATE INDEX IF NOT EXISTS idx_mzpm_tokens_user ON mzpm_tokens(user_id);
`;

export async function openDb(connect) {
  const db = await connect({
    databaseId: process.env.NXMIRROR_APP_DB_ID,
    password: process.env.NXMIRROR_APP_DB_PASSWORD,
  });
  return db;
}

let schemaReady = null;
export function ensureSchema(db) {
  if (!schemaReady) {
    schemaReady = db.exec(SCHEMA_SQL).then(() => true);
    schemaReady.catch(() => { schemaReady = null; });
  }
  return schemaReady;
}

// Serialize database writes inside one function instance; cross-instance
// races are handled by CAS checks + retries at the call sites.
let writeChain = Promise.resolve();
export function serialized(fn) {
  const p = writeChain.then(fn, fn);
  writeChain = p.then(() => {}, () => {});
  return p;
}

// Compare-and-swap style write helper: runs `attempt()` which must perform a
// guarded UPDATE ... WHERE guard and return { changes, verify } where verify
// re-reads the row. Retries on conflict.
export async function casRetry(attempt, tries = 4) {
  let lastErr;
  for (let i = 0; i < tries; i++) {
    try {
      const res = await attempt();
      if (res === false) {
        lastErr = new Error("conflict");
        continue;
      }
      return res;
    } catch (e) {
      lastErr = e;
      if (e && /conflict|locked|busy/i.test(String(e && e.message))) continue;
      throw e;
    }
  }
  throw lastErr || new Error("conflict");
}

// NxDB exhibits brief read-after-write visibility windows under load.
// Reads that MUST observe a just-committed write go through eventualRead.
export async function eventualRead(fn, { attempts = 5, delayMs = 200 } = {}) {
  let lastErr;
  for (let i = 0; i < attempts; i++) {
    try {
      const res = await fn();
      if (res !== null && res !== undefined && !(Array.isArray(res) && res.length === 0)) return res;
      lastErr = new Error("eventual_read_empty");
    } catch (e) {
      lastErr = e;
      const msg = String(e && e.message || e);
      if (!/not found|no such|empty|eventual/i.test(msg) && i === 0) throw e; // hard error: don't retry
    }
    await new Promise((r) => setTimeout(r, delayMs * (i + 1)));
  }
  throw lastErr || new Error("eventual_read_failed");
}

export function sha256Hex(data) {
  return createHash("sha256").update(data).digest("hex");
}
