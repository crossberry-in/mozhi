'use strict';
/*
 * Mozhi package manager — minimal ZIP reader/writer (no dependencies).
 *
 * Reader: parses the End of Central Directory + central directory, then
 * inflates entries. Only methods 0 (stored) and 8 (deflate) are accepted —
 * exactly what `git archive`, `zip` and this writer produce.
 *
 * Security: entry names are validated against path traversal ("..",
 * absolute paths, drive letters) before extraction, and total output size
 * is capped (zip-bomb guard).
 */

const zlib = require('zlib');

const LIMITS = {
  maxEntries: 4096,
  maxFileBytes: 64 * 1024 * 1024,
  maxTotalBytes: 128 * 1024 * 1024,
};

function crc32(buf) {
  if (typeof zlib.crc32 === 'function') return zlib.crc32(buf) >>> 0;
  // Fallback table-based CRC-32 (IEEE) for Node builds without zlib.crc32.
  let table = crc32._table;
  if (!table) {
    table = crc32._table = new Int32Array(256);
    for (let n = 0; n < 256; n++) {
      let c = n;
      for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1);
      table[n] = c;
    }
  }
  let c = -1;
  for (let i = 0; i < buf.length; i++) c = (c >>> 8) ^ table[(c ^ buf[i]) & 0xFF];
  return (c ^ -1) >>> 0;
}

/* Reject unsafe entry names. Returns normalized forward-slash name or throws. */
function safeEntryName(name) {
  let n = String(name).replace(/\\/g, '/');
  if (/^[A-Za-z]:/.test(n)) throw new Error('unsafe zip entry (drive path): ' + name);
  if (n.startsWith('/')) throw new Error('unsafe zip entry (absolute path): ' + name);
  if (n.includes('\0')) throw new Error('unsafe zip entry (NUL byte)');
  const parts = n.split('/').filter((p) => p.length && p !== '.');
  for (const p of parts) {
    if (p === '..') throw new Error('unsafe zip entry (traversal): ' + name);
  }
  return parts.join('/');
}

/* Find the End Of Central Directory record. Returns {count, cdSize, cdOffset}. */
function findEOCD(buf) {
  const minEOCD = 22;
  const scanWindow = Math.min(buf.length, 22 + 0xFFFF);
  const start = buf.length - minEOCD;
  for (let i = start; i >= buf.length - scanWindow; i--) {
    if (buf[i] === 0x50 && buf[i + 1] === 0x4b && buf[i + 2] === 0x05 && buf[i + 3] === 0x06) {
      const count = buf.readUInt16LE(i + 10);
      const cdSize = buf.readUInt32LE(i + 12);
      let cdOffset = buf.readUInt32LE(i + 16);
      // ZIP64 marker: 0xFFFFFFFF means real values live in a ZIP64 EOCD locator.
      if (cdOffset === 0xFFFFFFFF || cdSize === 0xFFFFFFFF || count === 0xFFFF) {
        throw new Error('ZIP64 archives are not supported');
      }
      return { count, cdSize, cdOffset };
    }
  }
  throw new Error('not a ZIP archive (no end-of-central-directory record)');
}

/* List central directory entries. */
function readCentralDirectory(buf) {
  const eocd = findEOCD(buf);
  const entries = [];
  let p = eocd.cdOffset;
  const end = eocd.cdOffset + eocd.cdSize;
  let n = 0;
  while (p + 46 <= end && n < eocd.count) {
    if (!(buf[p] === 0x50 && buf[p + 1] === 0x4b && buf[p + 2] === 0x01 && buf[p + 3] === 0x02)) {
      throw new Error('corrupt ZIP central directory at offset ' + p);
    }
    const flags = buf.readUInt16LE(p + 8);
    const method = buf.readUInt16LE(p + 10);
    const crc = buf.readUInt32LE(p + 16);
    const compressedSize = buf.readUInt32LE(p + 20);
    const size = buf.readUInt32LE(p + 24);
    const nameLen = buf.readUInt16LE(p + 28);
    const extraLen = buf.readUInt16LE(p + 30);
    const commentLen = buf.readUInt16LE(p + 32);
    const localOffset = buf.readUInt32LE(p + 42);
    const name = buf.slice(p + 46, p + 46 + nameLen).toString('utf8');

    // data offset comes from the LOCAL header (its name/extra lengths may differ)
    if (!(buf[localOffset] === 0x50 && buf[localOffset + 1] === 0x4b && buf[localOffset + 2] === 0x03 && buf[localOffset + 3] === 0x04)) {
      throw new Error('corrupt ZIP local header for entry ' + name);
    }
    const lNameLen = buf.readUInt16LE(localOffset + 26);
    const lExtraLen = buf.readUInt16LE(localOffset + 28);
    const dataOffset = localOffset + 30 + lNameLen + lExtraLen;

    entries.push({
      name,
      flags,
      method,
      crc,
      compressedSize,
      size,
      dataOffset,
      dir: name.endsWith('/'),
    });
    p += 46 + nameLen + extraLen + commentLen;
    n++;
  }
  return entries;
}

/* Extract one entry to a Buffer (decompressed, CRC-verified). */
function extractEntry(buf, entry) {
  if (entry.dir) return Buffer.alloc(0);
  if (entry.size > LIMITS.maxFileBytes) {
    throw new Error('zip entry too large: ' + entry.name);
  }
  const raw = buf.slice(entry.dataOffset, entry.dataOffset + entry.compressedSize);
  let out;
  if (entry.method === 0) {
    out = Buffer.from(raw);
  } else if (entry.method === 8) {
    out = zlib.inflateRawSync(raw, { maxOutputLength: LIMITS.maxFileBytes });
  } else {
    throw new Error('unsupported zip compression method ' + entry.method + ' for ' + entry.name);
  }
  if (out.length !== entry.size) {
    throw new Error('zip entry size mismatch for ' + entry.name);
  }
  if (entry.crc && crc32(out) !== entry.crc) {
    throw new Error('zip entry CRC mismatch for ' + entry.name);
  }
  return out;
}

/* Read a zip Buffer → Map<safeName, Buffer> (directories omitted). */
function readZip(buf) {
  const entries = readCentralDirectory(buf);
  if (entries.length > LIMITS.maxEntries) throw new Error('zip has too many entries');
  const files = new Map();
  let total = 0;
  for (const e of entries) {
    if (e.dir) continue;
    const name = safeEntryName(e.name);
    if (!name) continue;
    const data = extractEntry(buf, e);
    total += data.length;
    if (total > LIMITS.maxTotalBytes) throw new Error('zip expands beyond ' + (LIMITS.maxTotalBytes / 1024 / 1024) + 'MB');
    files.set(name, data);
  }
  return files;
}

/* ------------------------------------------------------------------ */
/* writer                                                              */
/* ------------------------------------------------------------------ */

function dosDateTime(d) {
  const time = ((d.getHours() & 0x1f) << 11) | ((d.getMinutes() & 0x3f) << 5) | ((Math.floor(d.getSeconds() / 2)) & 0x1f);
  const date = (((d.getFullYear() - 1980) & 0x7f) << 9) | (((d.getMonth() + 1) & 0x0f) << 5) | (d.getDate() & 0x1f);
  return { time, date };
}

/* Build a zip archive from Map<name(string, forward slashes), Buffer>. */
function writeZip(files) {
  const chunks = [];
  const central = [];
  const now = dosDateTime(new Date());
  let offset = 0;

  const names = Array.from(files.keys()).sort();
  for (const name of names) {
    const safe = safeEntryName(name);
    if (!safe) throw new Error('invalid entry name: ' + name);
    const data = files.get(name);
    const compressed = zlib.deflateRawSync(data, { level: 6 });
    const useDeflate = compressed.length < data.length;
    const body = useDeflate ? compressed : data;
    const method = useDeflate ? 8 : 0;
    const crc = crc32(data);

    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0);
    local.writeUInt16LE(20, 4);           // version needed
    local.writeUInt16LE(0x0800, 6);       // UTF-8 names flag
    local.writeUInt16LE(method, 8);
    local.writeUInt16LE(now.time, 10);
    local.writeUInt16LE(now.date, 12);
    local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(body.length, 18);
    local.writeUInt32LE(data.length, 22);
    const nameBuf = Buffer.from(safe, 'utf8');
    local.writeUInt16LE(nameBuf.length, 26);
    local.writeUInt16LE(0, 28);

    chunks.push(local, nameBuf, body);

    const cen = Buffer.alloc(46);
    cen.writeUInt32LE(0x02014b50, 0);
    cen.writeUInt16LE(0x031e, 4);         // made by unix, zip 3.0
    cen.writeUInt16LE(20, 6);
    cen.writeUInt16LE(0x0800, 8);
    cen.writeUInt16LE(method, 10);
    cen.writeUInt16LE(now.time, 12);
    cen.writeUInt16LE(now.date, 14);
    cen.writeUInt32LE(crc, 16);
    cen.writeUInt32LE(body.length, 20);
    cen.writeUInt32LE(data.length, 24);
    cen.writeUInt16LE(nameBuf.length, 28);
    cen.writeUInt16LE(0, 30);             // extra
    cen.writeUInt16LE(0, 32);             // comment
    cen.writeUInt16LE(0, 34);             // disk
    cen.writeUInt16LE(0, 36);             // internal attrs
    cen.writeUInt32LE(0x81a40000, 38);    // external attrs: 0644 regular file
    cen.writeUInt32LE(offset, 42);
    central.push(Buffer.concat([cen, nameBuf]));

    offset += local.length + nameBuf.length + body.length;
  }

  const cdBuf = Buffer.concat(central);
  const eocd = Buffer.alloc(22);
  eocd.writeUInt32LE(0x06054b50, 0);
  eocd.writeUInt16LE(0, 8);
  eocd.writeUInt16LE(names.length, 10);
  eocd.writeUInt32LE(cdBuf.length, 12);
  eocd.writeUInt32LE(offset, 16);
  eocd.writeUInt16LE(0, 20);

  return Buffer.concat([...chunks, cdBuf, eocd]);
}

module.exports = { readZip, writeZip, crc32, safeEntryName, LIMITS };
