'use strict';
// NxMirror's public Mozhi resolver. No account or credentials are needed.
const DEFAULT_URL = 'https://nxmirror.netlify.app';
const MAX_ARCHIVE = 8 * 1024 * 1024;
const validName = (name) => /^[A-Za-z_][A-Za-z0-9_-]*$/.test(name);

function baseUrl() {
  return (process.env.MOZHI_NXMIRROR_URL || DEFAULT_URL).replace(/\/+$/, '');
}

async function resolve(name, version) {
  if (!validName(name)) throw new Error('invalid NxMirror package name: ' + name);
  const url = baseUrl() + '/api/registry/mz/resolve/' + encodeURIComponent(name) +
    (version ? '/' + encodeURIComponent(version) : '');
  const res = await fetch(url, { signal: AbortSignal.timeout(15000) });
  if (!res.ok) throw new Error('NxMirror resolve failed for ' + name + ' (HTTP ' + res.status + ')');
  const record = await res.json();
  if (record.success !== true || record.name !== name || typeof record.version !== 'string' ||
      !/^[a-f0-9]{64}$/i.test(record.sha256 || '') || typeof record.downloadUrl !== 'string' ||
      (record.dependencies !== undefined && (!Array.isArray(record.dependencies) ||
        record.dependencies.some((d) => typeof d !== 'string' || !validName(d))))) {
    throw new Error('invalid NxMirror resolver response for ' + name);
  }
  if (version && record.version !== version) throw new Error('NxMirror returned the wrong version for ' + name);
  return record;
}

async function download(record) {
  const url = new URL(record.downloadUrl, baseUrl());
  if (!['https:', 'http:'].includes(url.protocol)) throw new Error('invalid NxMirror download URL');
  const res = await fetch(url, { signal: AbortSignal.timeout(30000) });
  if (!res.ok) throw new Error('NxMirror download failed (HTTP ' + res.status + ')');
  if (Number(res.headers.get('content-length')) > MAX_ARCHIVE) throw new Error('NxMirror archive too large');
  const chunks = [];
  let size = 0;
  for await (const chunk of res.body) {
    size += chunk.length;
    if (size > MAX_ARCHIVE) throw new Error('NxMirror archive too large');
    chunks.push(chunk);
  }
  return Buffer.concat(chunks);
}

module.exports = { resolve, download, baseUrl, DEFAULT_URL };
