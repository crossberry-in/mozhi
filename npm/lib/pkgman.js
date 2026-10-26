'use strict';
/*
 * Mozhi package manager — install / uninstall / list / verify.
 *
 * Package layout (inside a release zip):
 *   package.toml          manifest: name, version, entry, description...
 *   src/mod.mz            entry module (default)
 *   examples/ tests/      optional
 *
 * Install targets:
 *   ~/.mozhi/pkg/<name>/      global (default)   — resolved by the interpreter
 *   ./.mozhi/pkg/<name>/      project (--local)
 *   ~/.mozhi/libs/...         legacy single-file registry libs
 *
 * Every install is verified before it lands: the zip must contain a
 * package.toml, the manifest must name the package and resolve to an
 * existing entry file, and entry names may not escape the package.
 */

const fs = require('fs');
const path = require('path');
const os = require('os');
const { readZip, writeZip } = require('./zip');
const reg = require('./registry');
const gh = require('./gh');

const MANIFEST = 'package.toml';
const ORIGIN_FILE = '.mozhi-pkg.json';

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

function pkgRoot(global_ = true) {
  if (global_) return path.join(os.homedir(), '.mozhi', 'pkg');
  return path.join(process.cwd(), '.mozhi', 'pkg');
}

function libsRoot(global_ = true) {
  if (global_) return path.join(os.homedir(), '.mozhi', 'libs');
  return path.join(process.cwd(), '.mozhi', 'libs');
}

/* Lenient manifest scan — mirrors the interpreter's mz_pkg.c parser:
 * any `key = "value"` line wins regardless of section headers. */
function parseManifest(text) {
  const out = {};
  const re = /^[ \t]*([A-Za-z_][A-Za-z0-9_-]*)[ \t]*=[ \t]*"([^"]*)"/gm;
  let m;
  while ((m = re.exec(text)) !== null) {
    if (!(m[1] in out)) out[m[1]] = m[2];
  }
  return out;
}

/* Default entry probing, same order as the interpreter. */
function resolveEntry(manifest, files, prefix) {
  const candidates = [];
  if (manifest.entry) candidates.push(manifest.entry);
  const name = manifest.name || 'mod';
  candidates.push('src/mod.mz', 'src/' + name + '.mz', name + '.mz', 'mod.mz', 'main.mz', 'index.mz');
  for (const c of candidates) {
    if (!c || c.startsWith('/') || c.includes('..') || /[\\]/.test(c)) continue;
    if (!/\.(mz|mozhi)$/.test(c)) continue;
    if (files.has(prefix + c)) return c;
  }
  return null;
}

/* Locate package.toml inside a zip file map: zip root or a single
 * top-level directory (git-archive style). Returns prefix ('' or 'dir/'). */
function findManifestPrefix(files) {
  if (files.has(MANIFEST)) return '';
  const tops = new Set();
  for (const name of files.keys()) {
    const slash = name.indexOf('/');
    if (slash > 0) tops.add(name.slice(0, slash));
  }
  if (tops.size === 1) {
    const prefix = Array.from(tops)[0] + '/';
    if (files.has(prefix + MANIFEST)) return prefix;
  }
  throw new Error(
    'package structure invalid: ' + MANIFEST + ' not found at zip root or in a single top-level directory'
  );
}

/* Verify a zip's package structure. Returns {manifest, prefix, entry, files}. */
function verifyZip(files, expectedName) {
  const prefix = findManifestPrefix(files);
  const manifest = parseManifest(files.get(prefix + MANIFEST).toString('utf8'));
  if (!manifest.name) {
    throw new Error('package structure invalid: ' + MANIFEST + ' has no "name" field');
  }
  if (expectedName && manifest.name !== expectedName) {
    throw new Error(
      'package structure invalid: manifest name "' + manifest.name + '" does not match expected "' + expectedName + '"'
    );
  }
  const entry = resolveEntry(manifest, files, prefix);
  if (!entry) {
    throw new Error(
      'package structure invalid: entry module not found (looked for ' +
      [manifest.entry, 'src/mod.mz', 'src/' + manifest.name + '.mz', manifest.name + '.mz']
        .filter(Boolean).join(', ') + ')'
    );
  }
  return { manifest, prefix, entry, files };
}

function writeOrigin(dir, origin) {
  fs.writeFileSync(path.join(dir, ORIGIN_FILE), JSON.stringify(origin, null, 2) + '\n');
}

function readOrigin(dir) {
  try {
    return JSON.parse(fs.readFileSync(path.join(dir, ORIGIN_FILE), 'utf8'));
  } catch {
    return null;
  }
}

/* Extract a verified package map into <root>/<name> (replacing any old copy). */
function extractTo(pkg, root, origin) {
  const dest = path.join(root, pkg.manifest.name);
  const staging = dest + '.tmp-' + process.pid;
  fs.rmSync(staging, { recursive: true, force: true });
  fs.mkdirSync(staging, { recursive: true });
  for (const [name, data] of pkg.files) {
    if (!name.startsWith(pkg.prefix) || name === pkg.prefix + ORIGIN_FILE) continue;
    const rel = name.slice(pkg.prefix.length);
    const target = path.join(staging, rel);
    fs.mkdirSync(path.dirname(target), { recursive: true });
    fs.writeFileSync(target, data);
  }
  writeOrigin(staging, origin);
  fs.rmSync(dest, { recursive: true, force: true });
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.renameSync(staging, dest);
  return dest;
}

/* ------------------------------------------------------------------ */
/* install                                                             */
/* ------------------------------------------------------------------ */

async function installFromZipBuffer(buf, origin) {
  const files = readZip(buf);
  const pkg = verifyZip(files, origin.expectedName);
  const root = pkgRoot(origin.local !== false);
  const dest = extractTo(pkg, root, {
    name: pkg.manifest.name,
    version: pkg.manifest.version || null,
    ...origin,
  });
  return { manifest: pkg.manifest, dest };
}

async function installFromGit(repo, tag, opts = {}) {
  const repoName = repo.split('/')[1];
  const release = tag ? await gh.releaseByTag(repo, tag) : await gh.latestRelease(repo);
  if (!release) {
    throw new Error(
      'no release found in ' + repo + (tag ? ' for tag ' + tag : '') +
      ' — packages install from tagged releases carrying <name>.mz.pkg.zip assets'
    );
  }
  // pkg name: try repo name first, then any single .mz.pkg.zip asset
  let asset = gh.pickAsset(release, repoName);
  if (!asset) {
    asset = gh.pickAsset(release, null);
  }
  if (!asset) {
    throw new Error(
      'release ' + (release.tag_name || '') + ' in ' + repo + ' has no <name>.mz.pkg.zip asset' +
      ' — found: ' + ((release.assets || []).map((a) => a.name).join(', ') || 'none')
    );
  }
  const buf = await gh.downloadAsset(asset);
  const expected = asset.name.replace(/\.mz\.pkg\.zip$/, '');
  const res = await installFromZipBuffer(buf, {
    kind: 'git',
    repo,
    tag: release.tag_name || tag || null,
    asset: asset.name,
    expectedName: opts.strictName ? expected : undefined,
  });
  return { ...res, release, asset };
}

/* Legacy single-file libs install into ~/.mozhi/libs/<path from the
 * registry>. A small ledger records where each one went so uninstall
 * and list work without re-fetching the registry. */
function libsLedgerPath(global_ = true) {
  return path.join(libsRoot(global_), '.mozhi-libs.json');
}

function libsLedgerRead(global_ = true) {
  try { return JSON.parse(fs.readFileSync(libsLedgerPath(global_), 'utf8')); }
  catch { return {}; }
}

function libsLedgerWrite(global_, data) {
  fs.mkdirSync(libsRoot(global_), { recursive: true });
  fs.writeFileSync(libsLedgerPath(global_), JSON.stringify(data, null, 2) + '\n');
}

async function installFromRegistry(entry, nameSpec, opts = {}) {
  if (entry.repo) {
    return installFromGit(entry.repo, opts.tag, { strictName: false });
  }
  // Legacy single-file library hosted in the mozhi-doc repo
  const src = entry.source || entry.install;
  if (!src) throw new Error('registry entry "' + entry.name + '" has neither "repo" nor "install"');
  const libsBase = (process.env.MOZHI_LIBS_URL ||
    'https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/libs/').replace(/\/+$/, '/');
  const url = libsBase + src.replace(/^\/+/, '');
  const res = await fetch(url, { signal: AbortSignal.timeout(15000) });
  if (!res.ok) throw new Error('download failed (HTTP ' + res.status + '): ' + url);
  const body = await res.text();
  if (body.length < 10) throw new Error('downloaded library looks empty: ' + url);

  const root = libsRoot(opts.local !== true);
  const rel = src.replace(/^\/+/, '');
  const dest = path.join(root, rel);
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.writeFileSync(dest, body);
  const ledger = libsLedgerRead(opts.local !== true);
  ledger[entry.name] = { path: rel, version: entry.version || null, installed_at: new Date().toISOString() };
  libsLedgerWrite(opts.local !== true, ledger);
  return {
    manifest: { name: entry.name, version: entry.version || null, description: entry.description },
    dest,
    legacy: true,
  };
}

async function installFromLocalZip(file) {
  const buf = fs.readFileSync(file);
  const res = await installFromZipBuffer(buf, {
    kind: 'local-zip',
    file: path.resolve(file),
    expectedName: undefined,
  });
  return res;
}

async function installFromLocalDir(dir) {
  const abs = path.resolve(dir);
  const manifestPath = path.join(abs, MANIFEST);
  if (!fs.existsSync(manifestPath)) {
    throw new Error('not a package directory (missing ' + MANIFEST + '): ' + abs);
  }
  const manifest = parseManifest(fs.readFileSync(manifestPath, 'utf8'));
  if (!manifest.name) throw new Error(MANIFEST + ' has no "name" field');
  const files = new Map();
  const walk = (d, rel) => {
    for (const e of fs.readdirSync(d, { withFileTypes: true })) {
      if (e.name === '.git' || e.name === ORIGIN_FILE) continue;
      const r = rel ? rel + '/' + e.name : e.name;
      if (e.isDirectory()) walk(path.join(d, e.name), r);
      else files.set(r, fs.readFileSync(path.join(d, e.name)));
    }
  };
  walk(abs, '');
  const pkg = verifyZip(files, undefined);
  if (!pkg) throw new Error('package verification failed');
  const root = pkgRoot(true);
  const dest = extractTo({ ...pkg, prefix: '' }, root, { kind: 'local-dir', file: abs });
  return { manifest, dest };
}

/* Install a spec string. Returns a result object; throws on failure. */
async function install(spec, opts = {}) {
  if (!spec) throw new Error('nothing to install — usage: mz install <name|@user/repo|file.mz.pkg.zip|dir>');
  const local = !!opts.local;

  // local zip file
  if (/\.mz\.pkg\.zip$/.test(spec) || (fs.existsSync(spec) && fs.statSync(spec).isFile() && spec.endsWith('.zip'))) {
    return installFromLocalZip(spec);
  }
  // local directory
  if (fs.existsSync(spec) && fs.statSync(spec).isDirectory()) {
    return installFromLocalDir(spec);
  }
  // @user/repo[@tag]
  if (spec.startsWith('@')) {
    const m = spec.match(/^@([^/@]+)\/([^/@]+)(?:@(.+))?$/);
    if (!m) throw new Error('invalid Git package spec: ' + spec + ' (expected @user/repo or @user/repo@tag)');
    return installFromGit(m[1] + '/' + m[2], m[3] || null, { local });
  }
  // registry name[@tag]
  const nm = spec.match(/^([^@]+)(?:@(.+))?$/);
  if (!nm) throw new Error('invalid package spec: ' + spec);
  const name = nm[1];
  const tag = nm[2] || null;
  const { registry, source } = await reg.fetchRegistry();
  const entry = reg.findPackage(registry, name);
  if (!entry) {
    throw new Error(
      'package "' + name + '" is not in the Mozhi registry.\n' +
      '  install from any Git repo:  mz install @username/repo\n' +
      '  search the registry:        mz search ' + name
    );
  }
  const res = await installFromRegistry(entry, name, { local, tag });
  return { ...res, registrySource: source };
}

/* ------------------------------------------------------------------ */
/* uninstall / list                                                    */
/* ------------------------------------------------------------------ */

function uninstall(name, opts = {}) {
  const removed = [];
  // 1. ledger-recorded legacy lib
  const ledger = libsLedgerRead(opts.local !== true);
  if (ledger[name] && ledger[name].path) {
    const p = path.join(libsRoot(opts.local !== true), ledger[name].path);
    if (fs.existsSync(p)) {
      fs.rmSync(p, { recursive: true, force: true });
      removed.push(p);
    }
    delete ledger[name];
    libsLedgerWrite(opts.local !== true, ledger);
  }
  // 2. package dir
  const dir = path.join(pkgRoot(opts.local !== true), name);
  if (fs.existsSync(dir)) {
    fs.rmSync(dir, { recursive: true, force: true });
    removed.push(dir);
  }
  // 3. conventional libs locations
  const libFile = path.join(libsRoot(opts.local !== true), name + '.mz');
  if (fs.existsSync(libFile)) {
    fs.rmSync(libFile, { force: true });
    removed.push(libFile);
  }
  const libDir = path.join(libsRoot(opts.local !== true), name);
  if (fs.existsSync(libDir) && fs.statSync(libDir).isDirectory()) {
    fs.rmSync(libDir, { recursive: true, force: true });
    removed.push(libDir);
  }
  if (!removed.length) {
    throw new Error('package "' + name + '" is not installed');
  }
  return removed;
}

function readManifestDir(dir) {
  const mp = path.join(dir, MANIFEST);
  if (!fs.existsSync(mp)) return null;
  return parseManifest(fs.readFileSync(mp, 'utf8'));
}

function listInstalled() {
  const rows = [];
  const root = pkgRoot(true);
  if (fs.existsSync(root)) {
    for (const e of fs.readdirSync(root, { withFileTypes: true })) {
      if (!e.isDirectory()) continue;
      const dir = path.join(root, e.name);
      const m = readManifestDir(dir);
      if (!m) continue;
      const origin = readOrigin(dir) || {};
      rows.push({
        name: m.name || e.name,
        version: m.version || null,
        source: origin.kind === 'git' ? (origin.repo + (origin.tag ? '@' + origin.tag : ''))
          : origin.kind === 'local-zip' ? 'zip: ' + (origin.file || '?')
          : origin.kind === 'local-dir' ? 'dir: ' + (origin.file || '?')
          : 'unknown',
        path: dir,
      });
    }
  }
  const libs = libsRoot(true);
  const ledger = libsLedgerRead(true);
  if (fs.existsSync(libs)) {
    for (const e of fs.readdirSync(libs, { withFileTypes: true })) {
      if (e.isFile() && e.name.endsWith('.mz')) {
        rows.push({ name: e.name.slice(0, -3), version: null, source: 'libs (single-file)', path: path.join(libs, e.name) });
      } else if (e.isDirectory() && fs.existsSync(path.join(libs, e.name, e.name + '.mz'))) {
        rows.push({ name: e.name, version: null, source: 'libs (directory)', path: path.join(libs, e.name) });
      }
    }
    for (const [name, rec] of Object.entries(ledger)) {
      if (rows.some((r) => r.path === path.join(libs, rec.path))) continue;
      rows.push({ name, version: rec.version, source: 'libs (registry)', path: path.join(libs, rec.path) });
    }
  }
  rows.sort((a, b) => a.name.localeCompare(b.name));
  return rows;
}

/* ------------------------------------------------------------------ */
/* author-side: pkg check / pkg zip                                    */
/* ------------------------------------------------------------------ */

/* Validate a package directory. Returns manifest + file map. Throws when invalid. */
function checkDir(dir) {
  const abs = path.resolve(dir || '.');
  const manifest = parseManifest(fs.readFileSync(path.join(abs, MANIFEST), 'utf8'));
  const files = new Map();
  const walk = (d, rel) => {
    for (const e of fs.readdirSync(d, { withFileTypes: true })) {
      if (['.git', '.github', 'node_modules', ORIGIN_FILE].includes(e.name)) continue;
      const r = rel ? rel + '/' + e.name : e.name;
      if (e.isDirectory()) walk(path.join(d, e.name), r);
      else files.set(r, fs.readFileSync(path.join(d, e.name)));
    }
  };
  walk(abs, '');
  const pkg = verifyZip(files, undefined);
  return { manifest: { ...pkg.manifest, entry: pkg.entry }, fileMap: files, files: files.size, abs };
}

/* Build <name>.mz.pkg.zip from a package directory. Returns output path. */
function zipDir(dir, outPath) {
  const info = checkDir(dir); // verifies before packaging
  const files = new Map();
  for (const [rel, data] of info.fileMap) files.set(info.manifest.name + '/' + rel, data);
  const buf = writeZip(files);
  const out = path.resolve(outPath || path.join(process.cwd(), info.manifest.name + '.mz.pkg.zip'));
  fs.writeFileSync(out, buf);
  return { out, name: info.manifest.name, version: info.manifest.version, count: info.files };
}

module.exports = {
  install, uninstall, listInstalled, checkDir, zipDir,
  parseManifest, verifyZip, findManifestPrefix, resolveEntry,
  pkgRoot, libsRoot, MANIFEST, ORIGIN_FILE,
};
