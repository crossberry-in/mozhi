// mzpm Cloud — package domain logic: name/manifest validation, ownership,
// publish pipeline, downloads, search and stats.
import { HttpError, json } from "./auth.mjs";
import { sha256Hex, serialized, casRetry, eventualRead } from "./db.mjs";
import { signDescriptor, keyId } from "./sign.mjs";
import {
  parseMzpkg, fileSha256, parseChecksumList, scanSecrets, LIMITS,
} from "./archive.mjs";

export const NAME_RE = /^[a-z0-9][a-z0-9_-]{1,62}[a-z0-9_-]$|^[a-z0-9]$/;
export const SCOPE_RE = /^@[a-z0-9][a-z0-9_-]{0,38}\/[a-z0-9][a-z0-9_.-]{0,62}$/;
export const SEMVER_RE = /^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-((?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*)(?:\.(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*))*))?(?:\+([0-9a-zA-Z-]+(?:\.[0-9a-zA-Z-]+)*))?$/;
export const RELEASE_TAGS = new Set(["latest", "stable", "beta", "alpha", "nightly"]);
export const ROLES = ["owner", "maintainer", "publisher", "collaborator"];
const RESERVED_PKG = new Set([
  "mzpm", "mpm", "mozhi", "registry", "cloud", "npm", "core", "std", "stdlib",
  "test", "tests", "mz", "sdk", "api", "admin", "root", "assets", "static",
]);

export function validatePkgName(name) {
  if (typeof name !== "string" || name.length > 100) return "invalid package name";
  const lower = name.toLowerCase();
  if (lower !== name) return "package names must be lowercase";
  if (name.startsWith("@")) {
    if (!SCOPE_RE.test(name)) return "scoped names must look like @username/package";
    const [scope, pkg] = name.slice(1).split("/");
    if (scope === pkg) return "scoped name is invalid";
  } else if (!NAME_RE.test(name)) {
    return "package names may contain a-z, 0-9, '-' and '_' (2-64 chars)";
  } else if (RESERVED_PKG.has(name)) {
    return `'${name}' is a reserved name and cannot be used`;
  }
  return null;
}

export function validateSemver(v) {
  if (typeof v !== "string" || !SEMVER_RE.test(v)) return "version must be valid semantic version (e.g. 1.2.3, 2.0.0-beta.1)";
  return null;
}

export function manifestError(manifest) {
  if (!manifest || typeof manifest !== "object") return "manifest.json is missing or invalid";
  const err = validatePkgName(manifest.name);
  if (err) return err;
  const verr = validateSemver(manifest.version);
  if (verr) return verr;
  if (manifest.tag && !RELEASE_TAGS.has(manifest.tag)) return `tag must be one of ${[...RELEASE_TAGS].join(", ")}`;
  for (const key of ["dependencies", "devDependencies", "optionalDependencies", "peerDependencies"]) {
    const deps = manifest[key];
    if (deps === undefined) continue;
    if (!deps || typeof deps !== "object" || Array.isArray(deps)) return `${key} must be an object`;
    for (const [name, range] of Object.entries(deps)) {
      if (validatePkgName(name)) return `invalid dependency name '${name}' in ${key}`;
      if (typeof range !== "string" || range.length > 40) return `invalid range for '${name}' in ${key}`;
    }
  }
  if (manifest.platforms !== undefined) {
    if (!Array.isArray(manifest.platforms)) return "platforms must be an array";
    for (const p of manifest.platforms) {
      if (typeof p !== "string") return "platforms entries must be strings";
    }
  }
  return null;
}

// ---------------------------------------------------------------- ownership
export async function getPackage(db, name) {
  const { rows } = await db.query(`SELECT * FROM mzpm_packages WHERE name = ?`, [name]);
  return rows[0] || null;
}

export async function getOwners(db, packageId) {
  const { rows } = await db.query(
    `SELECT o.user_id, o.role, o.added_at, u.username
     FROM mzpm_owners o JOIN mzpm_users u ON u.id = o.user_id
     WHERE o.package_id = ? ORDER BY CASE o.role WHEN 'owner' THEN 0 WHEN 'maintainer' THEN 1 WHEN 'publisher' THEN 2 ELSE 3 END, u.username`,
    [packageId],
  );
  return rows;
}

export async function requireRole(db, packageId, userId, minRole) {
  const owners = await getOwners(db, packageId);
  const mine = owners.find((o) => o.user_id === userId);
  if (!mine) throw new HttpError("forbidden", "You are not a maintainer of this package.", 403);
  const have = ROLES.indexOf(mine.role);
  const need = ROLES.indexOf(minRole);
  if (have > need) {
    throw new HttpError("forbidden", `This action requires the '${minRole}' role.`, 403);
  }
  return mine;
}

export async function canRead(db, pkg, auth) {
  if (!pkg || pkg.access !== "private") return true;
  if (!auth) return false;
  if (auth.role === "admin") return true;
  const owners = await getOwners(db, pkg.id);
  return owners.some((o) => o.user_id === auth.userId);
}

// ---------------------------------------------------------------- publish
const MAX_README = 256 * 1024;

export async function publishPackage(db, storage, auth, name, bodyBuffer, meta) {
  return serialized(async () => {
    const { entries, totalUncompressed } = parseMzpkg(bodyBuffer);
    const byName = new Map(entries.map((e) => [e.name, e]));

    const manifestEntry = byName.get("manifest.json");
    if (!manifestEntry) throw new HttpError("invalid_package", "manifest.json is missing from the archive.", 400);
    let manifest;
    try { manifest = JSON.parse(manifestEntry.data.toString("utf8")); } catch {
      throw new HttpError("invalid_manifest", "manifest.json is not valid JSON.", 400);
    }
    const mErr = manifestError(manifest);
    if (mErr) throw new HttpError("invalid_manifest", mErr, 400);
    if (manifest.name !== name) {
      throw new HttpError("name_mismatch", `manifest.json declares '${manifest.name}' but you are publishing '${name}'.`, 400);
    }

    const mzToml = byName.get("mz.toml");
    if (!mzToml) throw new HttpError("invalid_package", "mz.toml is missing from the archive.", 400);

    // Publisher checksums are verified, never trusted: recompute everything.
    const checksumEntry = byName.get("metadata/checksum.sha256");
    const published = parseChecksumList(checksumEntry ? checksumEntry.data.toString("utf8") : "");
    const fileList = Array.isArray(manifest.files) ? manifest.files : [];
    for (const e of entries) {
      if (e.name === "metadata/checksum.sha256" || e.name === "metadata/signature.sig") continue;
      const actual = fileSha256(e.data);
      if (published[e.name] && published[e.name] !== actual) {
        throw new HttpError("checksum_mismatch", `Publisher checksum mismatch for '${e.name}'.`, 400);
      }
      const declared = fileList.find((f) => f.path === e.name);
      if (declared && declared.sha256 !== actual) {
        throw new HttpError("checksum_mismatch", `Manifest checksum mismatch for '${e.name}'.`, 400);
      }
    }

    // Secret / credential scan (source files only).
    const findings = scanSecrets(entries);
    if (findings.length) {
      throw new HttpError(
        "secret_scan",
        `Possible credentials detected: ${findings.map((f) => `${f.type} in ${f.file}`).join("; ")}. Remove them and try again.`,
        422,
      );
    }

    // Provenance from publisher must be JSON if present.
    let provenance = {};
    const provEntry = byName.get("metadata/provenance.json");
    if (provEntry) {
      try { provenance = JSON.parse(provEntry.data.toString("utf8")); } catch {
        throw new HttpError("invalid_package", "metadata/provenance.json is not valid JSON.", 400);
      }
    }

    const tag = RELEASE_TAGS.has(meta.tag) ? meta.tag : (manifest.tag || "latest");
    const access = meta.access === "private" || meta.access === "public"
      ? meta.access
      : (manifest.access === "private" ? "private" : "public");
    const now = Date.now();
    const sha256 = sha256Hex(bodyBuffer);

    // Package row + ownership
    let pkg = await getPackage(db, name);
    if (!pkg) {
      // new package: the scope of a scoped name must match the publisher
      if (name.startsWith("@")) {
        const scope = name.slice(1).split("/")[0];
        if (scope !== auth.username && auth.role !== "admin") {
          throw new HttpError("forbidden", `Scoped packages must be published under your own scope (@${auth.username}/...).`, 403);
        }
      }
      const insPkg = await casRetry(() =>
        db.query(
          `INSERT INTO mzpm_packages (name, publisher_id, description, license, repo, readme, access, created_at, updated_at, downloads)
           VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 0)`,
          [name, auth.userId, String(manifest.description || "").slice(0, 400), String(manifest.license || "").slice(0, 64),
           String(manifest.repo || "").slice(0, 300), "", access, now, now],
        ).then((r) => (r.changes || r.lastInsertRowid) ? r : false),
      );
      // Prefer the insert's own rowid (no read needed). Only fall back to a
      // re-read when the driver did not report one.
      const newId = Number(insPkg.lastInsertRowid);
      if (Number.isInteger(newId) && newId > 0) {
        pkg = { id: newId, name, access };
      } else {
        pkg = await eventualRead(() => getPackage(db, name), { attempts: 8, delayMs: 300 }).catch(() => null);
        if (!pkg) throw new HttpError("internal", "Package creation is still settling — please retry in a moment.", 503);
      }
      await casRetry(() =>
        db.query(
          `INSERT OR IGNORE INTO mzpm_owners (package_id, user_id, role, added_at, added_by) VALUES (?, ?, 'owner', ?, ?)`,
          [pkg.id, auth.userId, now, auth.userId],
        ).then((r) => (r.changes || r.lastInsertRowid) ? true : false),
      );
    } else {
      await requireRole(db, pkg.id, auth.userId, "publisher");
    }

    // Duplicate versions are immutable.
    const dup = await db.query(`SELECT id FROM mzpm_versions WHERE package_id = ? AND version = ?`, [pkg.id, manifest.version]);
    if (dup.rows.length) {
      throw new HttpError("version_exists", `${name}@${manifest.version} is already published. Published versions are immutable — release a new version.`, 409);
    }

    // README (from archive if provided)
    let readme = "";
    const readmeName = typeof manifest.readme === "string" ? manifest.readme.replace(/^\.?\//, "") : "README.md";
    const readmeEntry = byName.get(readmeName) || byName.get("README.md");
    if (readmeEntry && readmeEntry.size <= MAX_README) readme = readmeEntry.data.toString("utf8").slice(0, MAX_README);

    // Durable artifact storage (private; downloads stream through the API).
    const objectPath = `mzpm/${name}/${manifest.version}.mzpkg`;
    const up = await storage.upload({
      path: objectPath,
      file: bodyBuffer,
      mime: "application/gzip",
      public: false,
    });
    const objectId = up.fileId ?? up.id ?? up.path;

    // Registry signature over the canonical descriptor (key id included).
    const descriptor = {
      name,
      version: manifest.version,
      sha256,
      size: bodyBuffer.length,
      publisher: auth.username,
      key_id: keyId(),
      timestamp: now,
    };
    let signed;
    try {
      signed = signDescriptor(descriptor);
    } catch (e) {
      await storage.delete(objectId).catch(() => {});
      throw new HttpError("signing_unconfigured", String(e.message || e), 500);
    }

    provenance.published_via = "mzpm-cloud/1.0";
    provenance.publisher = auth.username;
    provenance.registry = process.env.MZPM_REGISTRY_IDENTITY || "https://cbmozhi.netlify.app/mzpm";
    provenance.files = entries.length;
    provenance.total_uncompressed = totalUncompressed;
    provenance.descriptor = descriptor; // exact signed descriptor (auditable)

    const ok = await casRetry(() =>
      db.query(
        `INSERT INTO mzpm_versions (package_id, version, tag, manifest, readme, sha256, signature, key_id, provenance, size, object_id, downloads, yanked, published_at)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0, 0, ?)`,
        [pkg.id, manifest.version, tag, JSON.stringify(manifest), readme, sha256, signed.signature, signed.key_id,
         JSON.stringify(provenance), bodyBuffer.length, objectId, now],
      ).then((r) => (r.changes || r.lastInsertRowid) ? true : false),
    );
    if (!ok) throw new HttpError("conflict", "Version insert failed.", 500);

    await db.query(
      `UPDATE mzpm_packages SET description = ?, license = ?, repo = ?, access = ?, updated_at = ? WHERE id = ?`,
      [String(manifest.description || pkg.description || "").slice(0, 400), String(manifest.license || pkg.license || "").slice(0, 64),
       String(manifest.repo || pkg.repo || "").slice(0, 300), access, now, pkg.id],
    );

    return {
      name,
      version: manifest.version,
      tag,
      access,
      sha256,
      size: bodyBuffer.length,
      key_id: signed.key_id,
      signature: signed.signature,
      url: `https://cbmozhi.netlify.app/mzpm/packages/${encodeURIComponent(name)}`,
      published_at: new Date(now).toISOString(),
      files: entries.length,
      warnings: LIMITS.maxCompressedBytes < 5 * 1024 * 1024 ? ["near upload limit"] : [],
    };
  });
}

// ---------------------------------------------------------------- downloads
export async function recordDownload(db, packageId, version) {
  const day = new Date().toISOString().slice(0, 10);
  await db.query(
    `INSERT INTO mzpm_downloads (day, package_id, version, count) VALUES (?, ?, ?, 1)
     ON CONFLICT(day, package_id, version) DO UPDATE SET count = count + 1`,
    [day, packageId, version],
  );
  await db.query(`UPDATE mzpm_packages SET downloads = downloads + 1 WHERE id = ?`, [packageId]);
  await db.query(`UPDATE mzpm_versions SET downloads = downloads + 1 WHERE package_id = ? AND version = ?`, [packageId, version]);
}

export async function latestVersion(db, pkg) {
  const { rows } = await db.query(
    `SELECT * FROM mzpm_versions WHERE package_id = ? AND yanked = 0
     ORDER BY CASE tag WHEN 'latest' THEN 0 ELSE 1 END, published_at DESC LIMIT 1`,
    [pkg.id],
  );
  return rows[0] || null;
}

// ---------------------------------------------------------------- search
export async function searchPackages(db, q, limit, offset) {
  const like = "%" + String(q || "").replace(/[%_]/g, (c) => "\\" + c) + "%";
  const params = [like, like];
  let sql = `SELECT p.id, p.name, p.description, p.access, p.downloads, p.created_at, p.updated_at,
                    v.version, v.published_at, u.username AS publisher
             FROM mzpm_packages p
             LEFT JOIN mzpm_versions v ON v.id = (
               SELECT v2.id FROM mzpm_versions v2 WHERE v2.package_id = p.id AND v2.yanked = 0
               ORDER BY CASE v2.tag WHEN 'latest' THEN 0 ELSE 1 END, v2.published_at DESC LIMIT 1)
             LEFT JOIN mzpm_users u ON u.id = p.publisher_id
             WHERE p.access = 'public' AND (p.name LIKE ? ESCAPE '\\' OR p.description LIKE ? ESCAPE '\\')`;
  const cnt = await db.query(
    `SELECT COUNT(*) AS n FROM mzpm_packages p WHERE p.access = 'public' AND (p.name LIKE ? ESCAPE '\\' OR p.description LIKE ? ESCAPE '\\')`,
    params,
  );
  sql += ` ORDER BY p.downloads DESC, p.updated_at DESC LIMIT ? OFFSET ?`;
  const { rows } = await db.query(sql, [...params, limit, offset]);
  return { total: cnt.rows[0].n, rows };
}

export async function registryStats(db) {
  const q = async (sql, params = []) => (await db.query(sql, params)).rows[0];
  const packages = await q(`SELECT COUNT(*) AS n FROM mzpm_packages WHERE access = 'public'`);
  const versions = await q(`SELECT COUNT(*) AS n FROM mzpm_versions`);
  const downloads = await q(`SELECT COALESCE(SUM(count), 0) AS n FROM mzpm_downloads`);
  const publishers = await q(`SELECT COUNT(DISTINCT publisher_id) AS n FROM mzpm_packages WHERE access = 'public'`);
  return {
    packages: packages.n,
    versions: versions.n,
    downloads: downloads.n,
    publishers: publishers.n,
  };
}
