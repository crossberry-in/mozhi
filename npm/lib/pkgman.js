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
const crypto = require('crypto');
const { readZip, writeZip, safeEntryName } = require('./zip');
const reg = require('./registry');
const gh = require('./gh');
const semver = require('./semver');
const nx = require('./nxmirror');
const { readTarGz } = require('./tar');

/* mozhi.toml is the canonical manifest name; package.toml remains
 * accepted for compatibility with packages published before v3.6. */
const MANIFEST = 'mozhi.toml';
const MANIFESTS = ['mozhi.toml', 'package.toml'];
const ORIGIN_FILE = '.mozhi-pkg.json';
const MAX_DEP_DEPTH = 10;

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
 * any `key = "value"` line wins regardless of section headers, except
 * that [dependencies] collects `name = "constraint"` pairs instead.
 * Returns { name, version, ..., dependencies: {pkg: constraint} }. */
function parseManifest(text) {
  const fields = {};
  const dependencies = {};
  let section = '';
  const depKey = /^[ \t]*([A-Za-z_][A-Za-z0-9_-]*)[ \t]*=[ \t]*"([^"]*)"/;
  for (const rawLine of String(text).split(/\r?\n/)) {
    // strip comments, but only # characters outside quoted strings
    let stripped = '';
    let inQuote = false;
    for (const ch of rawLine) {
      if (ch === '"') inQuote = !inQuote;
      if (ch === '#' && !inQuote) break;
      stripped += ch;
    }
    const line = stripped.trim();
    if (!line) continue;
    const sec = /^\[+\s*([^\]\s]+)\s*\]+$/.exec(line);
    if (sec) { section = sec[1].toLowerCase(); continue; }
    const m = depKey.exec(line);
    if (!m) continue;
    if (section === 'dependencies') {
      dependencies[m[1]] = m[2];
    } else if (!(m[1] in fields)) {
      fields[m[1]] = m[2];
    }
  }
  fields.dependencies = dependencies;
  return fields;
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

/* Locate a manifest inside a zip file map: zip root or a single
 * top-level directory (git-archive style). Returns prefix ('' or 'dir/'). */
function findManifestPrefix(files) {
  const has = (p) => MANIFESTS.some((m) => files.has(p + m));
  if (has('')) return '';
  const tops = new Set();
  for (const name of files.keys()) {
    const slash = name.indexOf('/');
    if (slash > 0) tops.add(name.slice(0, slash));
  }
  if (tops.size === 1) {
    const prefix = Array.from(tops)[0] + '/';
    if (has(prefix)) return prefix;
  }
  throw new Error(
    'package structure invalid: ' + MANIFEST + ' (or package.toml) not found at zip root or in a single top-level directory'
  );
}

function readManifestFrom(files, prefix) {
  for (const m of MANIFESTS) {
    const f = files.get(prefix + m);
    if (f !== undefined) return { name: m, text: f.toString('utf8') };
  }
  return null;
}

/* Shared by author-side build requests and archive validation. */
function validateBinaryPath(binary) {
  const safe = safeEntryName(binary);
  if (!safe || safe !== binary || safe === ORIGIN_FILE || /\.(mz|mozhi|toml)$/.test(safe)) {
    throw new Error('package binary must be a canonical relative artifact path, not a source/manifest file');
  }
  return safe;
}

/* Verify a zip's package structure. Returns {manifestFile, manifest, prefix, entry, files}. */
function verifyZip(files, expectedName) {
  const prefix = findManifestPrefix(files);
  const mf = readManifestFrom(files, prefix);
  const manifest = parseManifest(mf.text);
  if (!manifest.name) {
    throw new Error('package structure invalid: ' + mf.name + ' has no "name" field');
  }
  if (!/^[A-Za-z_][A-Za-z0-9_-]*$/.test(manifest.name)) {
    throw new Error('invalid package name: ' + manifest.name);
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
  if (manifest.binary) {
    const binary = validateBinaryPath(manifest.binary);
    if (binary === entry || !files.has(prefix + binary)) {
      throw new Error('package binary must be an existing, canonical relative artifact path, not a source/manifest file');
    }
  }
  return { manifestFile: mf.name, manifest, prefix, entry, files };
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
  // Only the manifest-declared optional tool gets execute permission.
  // Never run package binaries or build hooks during installation.
  if (pkg.manifest.binary) fs.chmodSync(path.join(staging, pkg.manifest.binary), 0o755);
  writeOrigin(staging, origin);
  fs.rmSync(dest, { recursive: true, force: true });
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.renameSync(staging, dest);
  return dest;
}

/* ------------------------------------------------------------------ */
/* checksums                                                           */
/* ------------------------------------------------------------------ */

function sha256hex(buf) {
  return crypto.createHash('sha256').update(buf).digest('hex');
}

/* Verify a downloaded zip against an expected sha256. Throws on mismatch. */
function assertChecksum(buf, expected, what) {
  if (!expected) return;
  const actual = sha256hex(buf);
  if (actual.toLowerCase() !== String(expected).toLowerCase()) {
    throw new Error(
      'integrity check failed for ' + what + ': sha256 ' + actual + ' != expected ' + expected +
      ' — the artifact does not match the published checksum and was NOT installed'
    );
  }
}

/* Look for a checksums-sha256.txt asset in a release and return the
 * checksum recorded for `assetName`, or null when absent. */
function findReleaseChecksum(release, assetName) {
  const assets = (release && release.assets) || [];
  const cs = assets.find((a) => /^checksums-sha256\.txt$/i.test(a.name));
  if (!cs) return null;
  return gh.downloadAsset(cs)
    .then((buf) => {
      const line = buf.toString('utf8').split(/\r?\n/)
        .find((l) => l.trim().endsWith('  ' + assetName) || l.trim().split(/\s+/)[1] === assetName);
      return line ? line.trim().split(/\s+/)[0] : null;
    })
    .catch(() => null);
}

/* ------------------------------------------------------------------ */
/* install                                                             */
/* ------------------------------------------------------------------ */

async function installFromZipBuffer(buf, origin) {
  assertChecksum(buf, origin.sha256, origin.asset || origin.file || 'package zip');
  const files = readZip(buf);
  const pkg = verifyZip(files, origin.expectedName);
  const root = pkgRoot(origin.local !== true);
  const dest = extractTo(pkg, root, {
    name: pkg.manifest.name,
    version: pkg.manifest.version || null,
    ...origin,
  });
  return { manifest: pkg.manifest, dest, manifestFile: pkg.manifestFile };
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
  const expected = asset.name.replace(/\.mz\.pkg\.zip$/, '');
  // integrity: prefer an explicit expected checksum, else the release
  // checksums-sha256.txt manifest when present
  let wantSha = opts.sha256 || null;
  if (!wantSha) {
    wantSha = await findReleaseChecksum(release, asset.name);
  }
  const buf = await gh.downloadAsset(asset);
  const res = await installFromZipBuffer(buf, {
    kind: 'git',
    repo,
    tag: release.tag_name || tag || null,
    asset: asset.name,
    sha256: wantSha,
    expectedName: opts.strictName ? expected : undefined,
    ...(opts.originExtra || {}),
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
  // Registry v2: per-version dist info with tags + checksums. Resolve the
  // best version matching opts.constraint (or an exact tag when given).
  if (entry.versions && typeof entry.versions === 'object') {
    const available = Object.keys(entry.versions);
    let chosen = null;
    if (opts.tag) {
      chosen = available.find((v) => entry.versions[v].tag === opts.tag) || null;
      if (!chosen) throw new Error('package "' + entry.name + '" has no version with tag ' + opts.tag + ' (published: ' + available.join(', ') + ')');
    } else {
      chosen = semver.bestMatch(available, opts.constraint || '*');
      if (!chosen) {
        throw new Error(
          'no version of "' + entry.name + '" satisfies constraint "' + (opts.constraint || '*') + '"' +
          ' (published: ' + available.join(', ') + ')'
        );
      }
    }
    const vinfo = entry.versions[chosen];
    const dist = vinfo.dist || {};
    if (entry.repo) {
      const res = await installFromGit(entry.repo, vinfo.tag || null, { local: opts.local, sha256: dist.sha256 || null });
      return { ...res, resolvedVersion: chosen };
    }
    if (dist.url) {
      const r = await fetch(dist.url, { signal: AbortSignal.timeout(30000) });
      if (!r.ok) throw new Error('download failed (HTTP ' + r.status + '): ' + dist.url);
      const buf = Buffer.from(await r.arrayBuffer());
      const res = await installFromZipBuffer(buf, {
        kind: 'registry', name: entry.name, version: chosen, asset: dist.asset || dist.url,
        sha256: dist.sha256 || null, local: opts.local,
        expectedName: entry.name,
      });
      return { ...res, resolvedVersion: chosen };
    }
    throw new Error('registry entry "' + entry.name + '" version ' + chosen + ' has no usable dist (repo or dist.url)');
  }
  // v1 fallback: entry-level repo or legacy single-file lib
  if (entry.repo) {
    return installFromGit(entry.repo, opts.tag, {
      local: opts.local,
      strictName: false,
      ...(opts.registryMeta ? { originExtra: { registry: opts.registryMeta.name } } : {}),
    });
  }
  // Registry-relative package ("rg inside relative pkg"): the entry points
  // at a file inside its own registry (source/install) instead of the
  // mozhi-doc libs — served from that registry's repo/dir/url.
  if ((entry.source || entry.install) && opts.registryMeta) {
    return installFromRegistrySource(entry, opts.registryMeta, opts);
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

async function installFromNxMirror(name, version, opts) {
  const record = await nx.resolve(name, version);
  if (opts.constraint && !semver.satisfies(record.version, opts.constraint)) {
    throw new Error('NxMirror version of "' + name + '" does not satisfy ' + opts.constraint);
  }
  const buf = await nx.download(record);
  assertChecksum(buf, record.sha256, name + ' archive');
  const pkg = verifyZip(readTarGz(buf), name);
  if (pkg.manifest.version !== record.version) throw new Error('NxMirror manifest version mismatch');
  if (record.modSha256) {
    if (!/^[a-f0-9]{64}$/i.test(record.modSha256)) throw new Error('invalid NxMirror module checksum');
    const mod = pkg.files.get(pkg.prefix + 'src/mod.mz');
    if (!mod) throw new Error('NxMirror package has no src/mod.mz');
    assertChecksum(mod, record.modSha256, name + ' module');
  }
  const deps = { ...pkg.manifest.dependencies };
  for (const dep of record.dependencies || []) {
    if (!Object.hasOwn(deps, dep)) deps[dep] = '*';
  }
  pkg.manifest.dependencies = deps;
  const dest = extractTo(pkg, pkgRoot(opts.local !== true), {
    kind: 'nxmirror', name, version: record.version, registry: nx.baseUrl(),
    sha256: record.sha256, local: !!opts.local, installed_at: new Date().toISOString(),
  });
  return { manifest: pkg.manifest, dest, manifestFile: pkg.manifestFile };
}

async function installFromLocalZip(file, opts = {}) {
  const buf = fs.readFileSync(file);
  const res = await installFromZipBuffer(buf, {
    kind: 'local-zip',
    file: path.resolve(file),
    local: !!opts.local,
    expectedName: undefined,
  });
  return res;
}

async function installFromLocalDir(dir, opts = {}) {
  const abs = path.resolve(dir);
  const mfName = MANIFESTS.find((m) => fs.existsSync(path.join(abs, m)));
  if (!mfName) {
    throw new Error('not a package directory (missing ' + MANIFEST + ' or package.toml): ' + abs);
  }
  const manifestPath = path.join(abs, mfName);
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
  const root = pkgRoot(opts.local !== true);
  const dest = extractTo({ ...pkg, prefix: '' }, root, { kind: 'local-dir', file: abs, local: !!opts.local });
  return { manifest, dest, manifestFile: pkg.manifestFile };
}

/* Install a package whose registry entry references a file inside its own
 * registry (relative pkg). GitHub registries serve it via raw/API
 * (token-authenticated for private registries); local/URL registries read
 * or fetch directly. Lands in ~/.mozhi/libs like other single-file libs,
 * with a ledger entry that records the source registry for uninstall and
 * `mz i rg remove` safety checks. */
async function installFromRegistrySource(entry, meta, opts = {}) {
  const src = String(entry.source || entry.install || '').replace(/^\/+/, '');
  if (!src || src.includes('..') || src.includes('\\')) {
    throw new Error('registry entry "' + entry.name + '" has an invalid relative source: ' + src);
  }
  let text;
  let source;
  if (meta.kind === 'local') {
    const base = path.resolve(meta.dir, meta.subpath || '');
    const target = path.resolve(base, src);
    if (target !== base && !target.startsWith(base + path.sep)) {
      throw new Error('registry-relative source escapes the registry directory: ' + src);
    }
    if (!fs.existsSync(target)) {
      throw new Error('registry-relative source not found: ' + target);
    }
    text = fs.readFileSync(target, 'utf8');
    source = target;
  } else if (meta.kind === 'github') {
    const rgm = require('./rg');
    const fetched = await rgm.fetchRepoFile(meta.repo, meta.branch || 'main',
      (meta.subpath ? meta.subpath + '/' : '') + src);
    text = fetched.text;
    source = fetched.source;
  } else if (meta.kind === 'url') {
    const url = meta.url.replace(/\/+$/, '') + '/' + src;
    let res;
    try {
      res = await fetch(url, { signal: AbortSignal.timeout(15000), headers: { 'user-agent': 'mozhi-pkg/3.16 (+https://github.com/crossberry-in/mozhi)' } });
    } catch (e) {
      throw new Error('network error fetching ' + url + ' (' + e.message + ')');
    }
    if (!res.ok) throw new Error('download failed (HTTP ' + res.status + '): ' + url);
    text = await res.text();
    source = url;
  } else {
    throw new Error('registry "' + meta.name + '" has unknown kind: ' + meta.kind);
  }
  if (text.length < 10) {
    throw new Error('registry-relative source looks empty: ' + src + ' (' + source + ')');
  }
  const root = libsRoot(opts.local !== true);
  const rel = (entry.import_as || entry.name) + '.mz';
  const dest = path.join(root, rel);
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.writeFileSync(dest, text);
  const ledger = libsLedgerRead(opts.local !== true);
  ledger[entry.name] = {
    path: rel,
    version: entry.version || null,
    registry: meta.name,
    source,
    installed_at: new Date().toISOString(),
  };
  libsLedgerWrite(opts.local !== true, ledger);
  return {
    manifest: { name: entry.name, version: entry.version || null, description: entry.description },
    dest,
    legacy: true,
    origin: { kind: 'registry', registry: meta.name, source },
  };
}

/* Install a spec string. Returns a result object; throws on failure. */
async function install(spec, opts = {}) {
  if (!spec) throw new Error('nothing to install — usage: mz install <name|@user/repo|file.mz.pkg.zip|dir>');
  const local = !!opts.local;

  // local zip file
  if (/\.mz\.pkg\.zip$/.test(spec) || (fs.existsSync(spec) && fs.statSync(spec).isFile() && spec.endsWith('.zip'))) {
    return finishInstall(await installFromLocalZip(spec, { local }), { local, noDeps: opts.noDeps, depth: opts.depth || 0, seen: opts.seen });
  }
  // local directory
  if (fs.existsSync(spec) && fs.statSync(spec).isDirectory()) {
    return finishInstall(await installFromLocalDir(spec, { local }), { local, noDeps: opts.noDeps, depth: opts.depth || 0, seen: opts.seen });
  }
  // @user/repo[@tag]
  if (spec.startsWith('@')) {
    const m = spec.match(/^@([^/@]+)\/([^/@]+)(?:@(.+))?$/);
    if (!m) throw new Error('invalid Git package spec: ' + spec + ' (expected @user/repo or @user/repo@tag)');
    const res = await installFromGit(m[1] + '/' + m[2], m[3] || null, { local });
    return finishInstall(res, { local, noDeps: opts.noDeps, depth: opts.depth || 0, seen: opts.seen });
  }
  // nx:name[@version] explicitly selects NxMirror; bare names fall back
  // only when absent from the existing registry (never on integrity failures).
  const nxSpec = spec.startsWith('nx:') ? spec.slice(3) : null;
  if (nxSpec !== null || opts.nxmirror) {
    const match = (nxSpec === null ? spec : nxSpec).match(/^([A-Za-z_][A-Za-z0-9_-]*)(?:@([^@/]+))?$/);
    if (!match) throw new Error('invalid NxMirror spec: ' + spec);
    const res = await installFromNxMirror(match[1], match[2] || null, { ...opts, local });
    return finishInstall(res, { ...opts, local, nxmirror: true, depth: opts.depth || 0 });
  }
  // registry name[@tag]
  const nm = spec.match(/^([^@]+)(?:@(.+))?$/);
  if (!nm) throw new Error('invalid package spec: ' + spec);
  const name = nm[1];
  const tag = nm[2] || null;
  const { registry, source } = await reg.fetchRegistry();
  const entry = reg.findPackage(registry, name);
  if (!entry) {
    // multi-registry: check every registry configured via `mz i rg add`,
    // in configuration order; NxMirror stays the last-resort fallback.
    let rgHit = null;
    let rgError = null;
    try {
      rgHit = await require('./rg').resolveForInstall(name);
    } catch (e) {
      rgError = e;
    }
    if (rgHit) {
      const res = await installFromRegistry(rgHit.entry, name, {
        local, tag, constraint: opts.constraint, registryMeta: rgHit.registry,
      });
      return finishInstall(res, { local, noDeps: opts.noDeps, depth: opts.depth || 0, seen: opts.seen, registrySource: rgHit.source });
    }
    let res;
    try {
      res = await installFromNxMirror(name, tag, { ...opts, local });
    } catch (e) {
      const extra = rgError ? '\n  configured registries: ' + require('./rg').renderError(rgError) : '';
      throw new Error(e.message + extra + '\n  install from any Git repo:  mz install @username/repo\n' +
        '  search the registry:        mz search ' + name);
    }
    return finishInstall(res, { ...opts, local, nxmirror: true, depth: opts.depth || 0 });
  }
  const res = await installFromRegistry(entry, name, { local, tag, constraint: opts.constraint });
  return finishInstall(res, { local, noDeps: opts.noDeps, depth: opts.depth || 0, seen: opts.seen, registrySource: source });
}

/* Install the [dependencies] declared by a freshly installed package.
 * Cycles and depth are bounded; already-installed versions that satisfy
 * the constraint are left alone. */
async function finishInstall(res, ctx) {
  const deps = (res.manifest && res.manifest.dependencies) || {};
  const names = Object.keys(deps);
  if (!names.length || ctx.noDeps || ctx.depth >= MAX_DEP_DEPTH) {
    if (ctx.depth >= MAX_DEP_DEPTH && names.length) {
      process.stderr.write('mz: warning: dependency chain deeper than ' + MAX_DEP_DEPTH + ' — remaining deps not installed\n');
    }
    return res;
  }
  const installed = [];
  for (const depName of names) {
    const constraint = deps[depName];
    const depDir = path.join(pkgRoot(ctx.local !== true), depName);
    const have = readManifestDir(depDir);
    if (have && have.version && semver.satisfies(have.version, constraint)) {
      installed.push({ name: depName, version: have.version, skipped: true });
      continue;
    }
    const sub = await install(depName, {
      local: ctx.local, constraint, noDeps: false, nxmirror: ctx.nxmirror,
      depth: ctx.depth + 1,
      seen: ctx.seen,
    });
    installed.push({ name: depName, version: sub.manifest ? sub.manifest.version : null, skipped: false });
  }
  return { ...res, dependencies: installed };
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
  /* Try every supported manifest name — legacy packages ship
   * package.toml, current scaffolds write mozhi.toml. Without the
   * fallback, `mz list` silently hid legacy packages after the
   * mozhi.toml migration. */
  for (const m of MANIFESTS) {
    const mp = path.join(dir, m);
    if (fs.existsSync(mp)) return parseManifest(fs.readFileSync(mp, 'utf8'));
  }
  return null;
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
      const base = origin.kind === 'git' ? (origin.repo + (origin.tag ? '@' + origin.tag : ''))
        : origin.kind === 'nxmirror' ? 'nxmirror: ' + origin.registry
        : origin.kind === 'local-zip' ? 'zip: ' + (origin.file || '?')
        : origin.kind === 'local-dir' ? 'dir: ' + (origin.file || '?')
        : origin.kind === 'registry' ? (origin.source || 'registry-relative')
        : 'unknown';
      rows.push({
        name: m.name || e.name,
        version: m.version || null,
        source: (origin.registry && origin.kind !== 'nxmirror' ? 'registry ' + origin.registry + ' · ' : '') + base,
        path: dir,
      });
    }
  }
  const libs = libsRoot(true);
  const ledger = libsLedgerRead(true);
  if (fs.existsSync(libs)) {
    const byPath = new Map(Object.entries(ledger).map(([n, r]) => [r.path, { name: n, ...r }]));
    for (const e of fs.readdirSync(libs, { withFileTypes: true })) {
      if (e.isFile() && e.name.endsWith('.mz')) {
        const rec = byPath.get(e.name);
        rows.push({
          name: e.name.slice(0, -3),
          version: (rec && rec.version) || null,
          source: rec ? 'registry ' + rec.registry + ' · ' + (rec.source || rec.name)
            : 'libs (single-file)',
          path: path.join(libs, e.name),
        });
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
/* update                                                              */
/* ------------------------------------------------------------------ */

/* Re-resolve and reinstall registry packages. `name` updates one package;
 * with no name, every installed package whose origin came from the
 * registry (or a git repo) is updated to the newest satisfying release. */
async function update(name, opts = {}) {
  const rows = listInstalled().filter((r) => r.source !== 'libs (single-file)');
  const targets = name ? rows.filter((r) => r.name === name) : rows;
  if (name && !targets.length) {
    throw new Error('package "' + name + '" is not installed — nothing to update');
  }
  const results = [];
  for (const t of targets) {
    const origin = readOrigin(t.path);
    const res = await install(t.name, { local: !!opts.local, noDeps: true, depth: MAX_DEP_DEPTH,
      nxmirror: origin && origin.kind === 'nxmirror' });
    const newVer = res.manifest ? res.manifest.version : null;
    results.push({ name: t.name, from: t.version, to: newVer, changed: newVer !== t.version });
  }
  return results;
}

/* ------------------------------------------------------------------ */
/* info                                                                */
/* ------------------------------------------------------------------ */

/* Details about an installed package: manifest fields, origin, deps. */
function info(name, opts = {}) {
  const rows = listInstalled();
  const row = rows.find((r) => r.name === name);
  if (!row) return null;
  const dir = row.path;
  const origin = readOrigin(dir) || {};
  let manifest = null;
  let manifestFile = null;
  for (const m of MANIFESTS) {
    const p = path.join(dir, m);
    if (fs.existsSync(p)) {
      manifestFile = m;
      manifest = parseManifest(fs.readFileSync(p, 'utf8'));
      break;
    }
  }
  return {
    name: row.name,
    version: row.version || (manifest && manifest.version) || null,
    path: dir,
    source: row.source,
    origin,
    manifestFile,
    manifest,
    installedAt: origin.installed_at || null,
  };
}

/* ------------------------------------------------------------------ */
/* author-side: pkg check / pkg zip                                    */
/* ------------------------------------------------------------------ */

/* Validate a package directory. Returns manifest + file map. Throws when invalid. */
function checkDir(dir) {
  const abs = path.resolve(dir || '.');
  const mf = MANIFESTS.find((m) => fs.existsSync(path.join(abs, m)));
  if (!mf) throw new Error('missing mozhi.toml or package.toml');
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
  return { manifest: { ...pkg.manifest, entry: pkg.entry }, fileMap: files, files: files.size, abs, manifestFile: pkg.manifestFile };
}

/* Build <name>.mz.pkg.zip from a package directory. Returns output path. */
function zipDir(dir, outPath) {
  const info = checkDir(dir); // verifies before packaging
  const files = new Map();
  for (const [rel, data] of info.fileMap) files.set(info.manifest.name + '/' + rel, data);
  const buf = writeZip(files);
  const out = path.resolve(outPath || path.join(process.cwd(), info.manifest.name + '.mz.pkg.zip'));
  fs.writeFileSync(out, buf);
  return { out, name: info.manifest.name, version: info.manifest.version, count: info.files, sha256: sha256hex(buf) };
}

module.exports = {
  install, uninstall, listInstalled, update, info, checkDir, zipDir,
  parseManifest, verifyZip, findManifestPrefix, resolveEntry, validateBinaryPath,
  pkgRoot, libsRoot, libsLedgerRead, MANIFEST, MANIFESTS, ORIGIN_FILE, sha256hex, readOrigin,
};
