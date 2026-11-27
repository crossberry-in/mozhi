'use strict';
// Restricted tar.gz reader: regular files/directories only, never filesystem links.
const { gunzipSync } = require('zlib');
const MAX_BYTES = 128 * 1024 * 1024;

function safeName(name) {
  if (!name || name.includes('\0') || name.includes('\\') || name.startsWith('/') ||
      /^[A-Za-z]:/.test(name) || name.split('/').includes('..')) {
    throw new Error('unsafe tar entry: ' + name);
  }
  return name.split('/').filter((p) => p && p !== '.').join('/');
}

function readTarGz(buf) {
  const tar = gunzipSync(buf, { maxOutputLength: MAX_BYTES });
  const files = new Map();
  const text = (b) => b.toString('utf8').replace(/\0.*$/s, '');
  const octal = (b) => {
    const s = text(b).trim();
    if (!/^[0-7]+$/.test(s)) throw new Error('invalid tar numeric field');
    return parseInt(s, 8);
  };
  let offset = 0;
  let count = 0;
  while (offset + 512 <= tar.length) {
    const h = tar.subarray(offset, offset + 512);
    if (h.every((b) => b === 0)) {
      if (tar.length - offset < 1024 || !tar.subarray(offset).every((b) => b === 0)) {
        throw new Error('invalid tar end marker');
      }
      return files;
    }
    if (++count > 4096) throw new Error('too many tar entries');
    let sum = 0;
    for (let i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? 32 : h[i];
    if (sum !== octal(h.subarray(148, 156))) throw new Error('tar header checksum mismatch');
    const size = octal(h.subarray(124, 136));
    const prefix = text(h.subarray(345, 500));
    const name = safeName((prefix ? prefix + '/' : '') + text(h.subarray(0, 100)));
    const type = h[156];
    // Fail closed on symlinks, hardlinks, devices and extension headers.
    if (![0, 48, 53].includes(type)) throw new Error('unsupported tar entry type: ' + name);
    if (size > 64 * 1024 * 1024 || offset + 512 + Math.ceil(size / 512) * 512 > tar.length) {
      throw new Error('truncated or oversized tar entry: ' + name);
    }
    if (type === 53 && size !== 0) throw new Error('invalid tar directory: ' + name);
    if (type !== 53) {
      if (!name || files.has(name)) throw new Error('duplicate or empty tar entry: ' + name);
      files.set(name, tar.subarray(offset + 512, offset + 512 + size));
    }
    offset += 512 + Math.ceil(size / 512) * 512;
  }
  throw new Error('truncated tar archive');
}

module.exports = { readTarGz };
