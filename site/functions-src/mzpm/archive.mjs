// mzpm Cloud — .mzpkg archive parsing and safety validation.
// A .mzpkg is a gzip-compressed POSIX ustar tar. The registry never trusts
// filenames, publisher checksums or metadata: it re-parses the archive and
// re-computes every digest itself. Uploaded code is never executed.
import { createHash } from "node:crypto";
import zlib from "node:zlib";

export const LIMITS = {
  maxCompressedBytes: 5 * 1024 * 1024 - 64 * 1024, // keep clear of the 6MB function body cap
  maxUncompressedBytes: 64 * 1024 * 1024,
  maxEntries: 4096,
  maxFileBytes: 16 * 1024 * 1024,
  maxPathLen: 240,
};

export class ArchiveError extends Error {
  constructor(code, message) {
    super(message);
    this.code = code;
    this.status = 400;
  }
}

function parseTarHeader(block) {
  const name = block.subarray(0, 100);
  const sizeField = block.subarray(124, 136);
  const typeflag = String.fromCharCode(block[156]);
  const prefix = block.subarray(345, 500);
  // ustar octal size
  let size = 0;
  let any = false;
  for (const b of sizeField) {
    if (b === 0 || b === 0x20) { if (any) break; continue; }
    if (b < 0x30 || b > 0x37) throw new ArchiveError("malformed_archive", "Invalid tar size field.");
    size = size * 8 + (b - 0x30);
    any = true;
  }
  const nul = (buf) => {
    const end = buf.indexOf(0);
    return (end === -1 ? buf : buf.subarray(0, end)).toString("utf8");
  };
  let fullName = nul(name);
  const pfx = nul(prefix);
  if (pfx) fullName = pfx + "/" + fullName;
  return { name: fullName, size, typeflag };
}

export function parseMzpkg(buffer) {
  if (!buffer || buffer.length < 64) throw new ArchiveError("malformed_archive", "Archive is empty or truncated.");
  if (buffer.length > LIMITS.maxCompressedBytes) {
    throw new ArchiveError("too_large", `Archive exceeds the ${Math.floor(LIMITS.maxCompressedBytes / 1024)} KiB upload limit.`);
  }
  let tar;
  try {
    tar = zlib.gunzipSync(buffer, { maxOutputLength: LIMITS.maxUncompressedBytes });
  } catch (e) {
    throw new ArchiveError("malformed_archive", "Archive is not a valid gzip stream.");
  }

  const entries = [];
  let offset = 0;
  let total = 0;
  while (offset + 512 <= tar.length) {
    const block = tar.subarray(offset, offset + 512);
    if (block.every((b) => b === 0)) break; // end-of-archive
    const { name, size, typeflag } = parseTarHeader(block);
    offset += 512;
    const data = tar.subarray(offset, offset + size);
    offset += Math.ceil(size / 512) * 512;

    validateEntry(name, typeflag);
    if (size > LIMITS.maxFileBytes) throw new ArchiveError("too_large", `File '${name}' exceeds the per-file size limit.`);
    total += size;
    if (total > LIMITS.maxUncompressedBytes) throw new ArchiveError("too_large", "Uncompressed archive exceeds the size limit.");
    entries.push({ name, size, typeflag, data: Buffer.from(data) });
    if (entries.length > LIMITS.maxEntries) throw new ArchiveError("too_many_files", "Archive contains too many files.");
  }
  if (!entries.length) throw new ArchiveError("malformed_archive", "Archive contains no files.");
  return { entries, totalUncompressed: total };
}

function validateEntry(name, typeflag) {
  if (!name || name.length > LIMITS.maxPathLen) throw new ArchiveError("unsafe_path", "Invalid entry path length.");
  if (name.includes("\\")) throw new ArchiveError("unsafe_path", "Backslashes are not allowed in archive paths.");
  if (name.startsWith("/") || /^[a-zA-Z]:/.test(name)) throw new ArchiveError("unsafe_path", "Absolute paths are not allowed.");
  if (name.includes("../") || name.includes("/..") || name === "..") throw new ArchiveError("unsafe_path", "Path traversal detected in archive.");
  const segs = name.split("/").filter((s) => s.length > 0);
  if (segs.some((s) => s === "." || s === ".." || s.length === 0)) throw new ArchiveError("unsafe_path", "Invalid path segment.");
  if (segs.some((s) => !/^[\w @.+\-()[\]]+$/.test(s))) throw new ArchiveError("unsafe_path", `Unsafe characters in path '${name}'.`);
  // Only regular files are accepted: symlinks, hardlinks, devices, dirs w/ data.
  if (typeflag !== "0" && typeflag !== "\0") {
    throw new ArchiveError("unsafe_entry", `Only regular files may be packaged (entry '${name}' is type '${typeflag}').`);
  }
}

// ---------------------------------------------------------------- checksums
export function fileSha256(data) {
  return createHash("sha256").update(data).digest("hex");
}

export function parseChecksumList(text) {
  const map = {};
  for (const line of String(text || "").split("\n")) {
    const m = /^\s*([0-9a-f]{64})\s+\*?(.+?)\s*$/.exec(line);
    if (m) map[m[2]] = m[1];
  }
  return map;
}

// ---------------------------------------------------------------- secret scan
const SECRET_PATTERNS = [
  { re: /-----BEGIN (?:RSA |EC |OPENSSH |PGP |DSA )?PRIVATE KEY-----/, label: "private key block" },
  { re: /\bAKIA[0-9A-Z]{16}\b/, label: "AWS access key id" },
  { re: /\bsk-(?:live|proj)-[A-Za-z0-9_-]{20,}\b/, label: "secret API key" },
  { re: /\bghp_[A-Za-z0-9]{36,}\b/, label: "GitHub token" },
  { re: /\bgithub_pat_[A-Za-z0-9_]{20,}\b/, label: "GitHub fine-grained token" },
  { re: /\bxox[baprs]-[A-Za-z0-9-]{10,}\b/, label: "Slack token" },
  { re: /\beyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}\b/, label: "hardcoded JWT credential" },
  { re: /\bnxdb_[A-Za-z0-9_-]{20,}\b/, label: "NxDB token" },
  { re: /\bpassword\s*[:=]\s*['"][^'"]{8,}['"]/i, label: "hardcoded password" },
  { re: /\bapi[_-]?key\s*[:=]\s*['"][A-Za-z0-9_-]{16,}['"]/i, label: "hardcoded API key" },
];

export function scanSecrets(entries) {
  const findings = [];
  for (const e of entries) {
    if (e.name === "manifest.json" || e.name === "mz.toml") continue;
    if (e.name.startsWith("metadata/")) continue;
    if (e.size > 2 * 1024 * 1024) continue;
    if (!/\.(mz|json|toml|md|txt|js|ts|py|rs|go|c|h|sh|ya?ml|env|cfg|ini|lock|cfg|conf|pem|key|env\..+)$/i.test(e.name)) continue;
    const text = e.data.toString("utf8");
    for (const p of SECRET_PATTERNS) {
      if (p.re.test(text)) findings.push({ file: e.name, type: p.label });
    }
  }
  return findings;
}
