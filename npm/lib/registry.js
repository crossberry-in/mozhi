'use strict';
/*
 * Mozhi package manager — registry client.
 *
 * The registry is a version-controlled JSON file in the public mozhi-doc
 * repository, so every registry change is auditable through git history:
 *
 *   https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/mozhi-registry.json
 *
 * Resolution order: $MOZHI_REGISTRY_URL (http/https/file) → remote with
 * timeout → ~/.mozhi/cache/registry.json (last good copy) → bundled
 * snapshot shipped inside the npm package.
 */

const fs = require('fs');
const path = require('path');
const os = require('os');

const DEFAULT_REGISTRY_URL =
  'https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/mozhi-registry.json';

function registryUrl() {
  return process.env.MOZHI_REGISTRY_URL || DEFAULT_REGISTRY_URL;
}

function cachePath() {
  return path.join(os.homedir(), '.mozhi', 'cache', 'registry.json');
}

function bundledSnapshotPath() {
  return path.join(__dirname, '..', 'registry.json');
}

function parseRegistry(text) {
  const data = JSON.parse(text);
  if (!data || !Array.isArray(data.packages)) {
    throw new Error('registry JSON has no "packages" array');
  }
  return data;
}

async function fetchRegistry(timeoutMs = 8000) {
  const url = registryUrl();
  const errors = [];

  // 1. explicit override (http/https via fetch, file:// via fs)
  if (url.startsWith('file://')) {
    const p = url.slice('file://'.length);
    return { registry: parseRegistry(fs.readFileSync(p, 'utf8')), source: 'file://' + p };
  }

  // 2. remote
  try {
    const res = await fetch(url, {
      signal: AbortSignal.timeout(timeoutMs),
      headers: { 'user-agent': 'mozhi-pkg/3.3 (+https://github.com/crossberry-in/mozhi)' },
    });
    if (!res.ok) throw new Error('HTTP ' + res.status);
    const text = await res.text();
    const registry = parseRegistry(text);
    try {
      fs.mkdirSync(path.dirname(cachePath()), { recursive: true });
      fs.writeFileSync(cachePath(), text);
    } catch { /* cache write is best-effort */ }
    return { registry, source: url };
  } catch (e) {
    errors.push('remote (' + url + '): ' + e.message);
  }

  // 3. last good cached copy
  try {
    const text = fs.readFileSync(cachePath(), 'utf8');
    return { registry: parseRegistry(text), source: 'cache: ' + cachePath() };
  } catch (e) {
    errors.push('cache: ' + e.message);
  }

  // 4. bundled snapshot
  try {
    const text = fs.readFileSync(bundledSnapshotPath(), 'utf8');
    return { registry: parseRegistry(text), source: 'bundled snapshot' };
  } catch (e) {
    errors.push('bundled: ' + e.message);
  }

  throw new Error('cannot load package registry:\n  ' + errors.join('\n  '));
}

/* Find a package entry by exact name or import_as. */
function findPackage(registry, name) {
  const pkgs = registry.packages || [];
  for (const p of pkgs) {
    if (p.name === name) return p;
  }
  for (const p of pkgs) {
    if (p.import_as === name && p.repo) return p; // alias only for repo-distributed pkgs
  }
  return null;
}

/* Search entries by substring across name/description/keywords/category. */
function searchPackages(registry, query) {
  const q = String(query || '').toLowerCase();
  return (registry.packages || []).filter((p) => {
    if (!q) return true;
    const hay = [p.name, p.description, p.category, ...(p.keywords || [])]
      .filter(Boolean).join(' ').toLowerCase();
    return hay.includes(q);
  });
}

module.exports = { registryUrl, fetchRegistry, findPackage, searchPackages, DEFAULT_REGISTRY_URL };
