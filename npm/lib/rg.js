'use strict';
/*
 * Mozhi package manager — registry manager (multi-registry support).
 *
 * `mz i rg` configures additional package registries next to the default
 * mozhi-doc registry. A registry is one of:
 *
 *   GitHub-hosted:   mz i rg add <user>/<repo> [--branch main] [--path sub/dir]
 *                    (manifest: mozhi-registry.json at the repo root or --path)
 *   Plain URL:       mz i rg add https://host/registry/
 *   Local directory: mz i rg add ./demo-registry     (demos, tests, offline)
 *
 * Config lives in ~/.mozhi/registries.json (mode 0600, never inside any
 * repository). Manifests are cached under ~/.mozhi/cache/registries/ so
 * installs and searches keep working offline after `mz i rg update`.
 *
 * Private registry auth: the GitHub token is read from $GITHUB_TOKEN /
 * $MOZHI_GH_TOKEN / $GH_TOKEN, or from ~/.mozhi/auth.json (mode 0600,
 * {"github": "..."}). Tokens are never written to source files, config
 * files or commits, and never printed.
 *
 * Failures use `mz: error RGxxxx: ...` codes plus a remediation hint.
 */

const fs = require('fs');
const path = require('path');
const os = require('os');
const reg = require('./registry');

const DEFAULT_REGISTRY_URL = reg.DEFAULT_REGISTRY_URL;
const MANIFEST_NAMES = ['mozhi-registry.json', 'registry.json'];
const NAME_RE = /^[A-Za-z_][A-Za-z0-9_-]*$/;
const REPO_RE = /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/;
const UA = 'mozhi-pkg/3.16 (+https://github.com/crossberry-in/mozhi)';
const TIMEOUT_MS = 10000;

function out(msg) {
  try { process.stdout.write(msg + '\n'); } catch { /* closed pipe */ }
}
function err(msg) {
  try { process.stderr.write(msg + '\n'); } catch { /* closed pipe */ }
}

/* ---------------- error codes ---------------- */

function fail(code, message, hint) {
  const e = new Error(message);
  e.rgCode = code;
  e.rgHint = hint;
  return e;
}

function renderError(e) {
  if (e && e.rgCode) {
    let s = 'mz: error ' + e.rgCode + ': ' + e.message;
    if (e.rgHint) s += '\n  hint: ' + e.rgHint;
    return s;
  }
  return 'mz: ' + (e && e.message ? e.message : String(e));
}

/* ---------------- config persistence ---------------- */

function configPath() {
  return path.join(os.homedir(), '.mozhi', 'registries.json');
}

function loadConfig() {
  try {
    const data = JSON.parse(fs.readFileSync(configPath(), 'utf8'));
    if (!data || !Array.isArray(data.registries)) throw new Error('bad shape');
    return data;
  } catch {
    return { version: 1, registries: [] };
  }
}

function saveConfig(cfg) {
  fs.mkdirSync(path.dirname(configPath()), { recursive: true });
  fs.writeFileSync(configPath(), JSON.stringify(cfg, null, 2) + '\n', { mode: 0o600 });
}

/* ---------------- token handling (never stored in any repo) ---------- */

function githubToken() {
  const env = process.env.GITHUB_TOKEN || process.env.MOZHI_GH_TOKEN || process.env.GH_TOKEN;
  if (env) return { token: env, source: 'env' };
  try {
    const p = path.join(os.homedir(), '.mozhi', 'auth.json');
    const data = JSON.parse(fs.readFileSync(p, 'utf8'));
    if (data && typeof data.github === 'string' && data.github) {
      const st = fs.statSync(p);
      if (st.mode & 0o077) {
        err('mz: warning: ' + p + ' is readable by group/others — run: chmod 600 ' + p);
      }
      return { token: data.github, source: 'auth.json' };
    }
  } catch { /* no auth file — public access only */ }
  return null;
}

function rawBase() {
  return (process.env.MOZHI_GH_RAW || 'https://raw.githubusercontent.com').replace(/\/+$/, '');
}

function apiBase() {
  return (process.env.MOZHI_GH_API || 'https://api.github.com').replace(/\/+$/, '');
}

/* Authorization header only for GitHub endpoints — never sent to
 * user-configured arbitrary URL registries. */
function authHeadersFor(url) {
  const auth = githubToken();
  if (!auth) return {};
  const ghHosted = url.startsWith(rawBase() + '/') || url.startsWith(apiBase() + '/');
  return ghHosted ? { authorization: 'Bearer ' + auth.token } : {};
}

/* ---------------- manifest fetching + validation ---------------- */

/* Fetch one file from a GitHub repo (raw first; API contents endpoint as
 * the private-repo / raw-blocked path, with token auth when available). */
async function fetchRepoFile(repo, branch, rel, timeoutMs = TIMEOUT_MS) {
  const clean = String(rel || '').replace(/^\/+|\/+$/g, '');
  const rawUrl = rawBase() + '/' + repo + '/' + branch + '/' + clean;
  let res;
  try {
    res = await fetch(rawUrl, {
      signal: AbortSignal.timeout(timeoutMs),
      headers: { 'user-agent': UA, ...authHeadersFor(rawUrl) },
    });
  } catch (e) {
    throw fail('RG2001', 'network error fetching ' + repo + ' (' + e.message + ')',
      'check your connection; `mz i rg update` refreshes caches');
  }
  if (res.ok) return { text: await res.text(), source: rawUrl };

  // raw failed — try the API contents endpoint (works for private repos
  // with a token, and for hosts where raw is unavailable)
  const apiUrl = apiBase() + '/repos/' + repo + '/contents/' + clean + '?ref=' + encodeURIComponent(branch);
  const auth = githubToken();
  try {
    res = await fetch(apiUrl, {
      signal: AbortSignal.timeout(timeoutMs),
      headers: {
        'user-agent': UA,
        accept: 'application/vnd.github.raw',
        ...(auth ? { authorization: 'Bearer ' + auth.token } : {}),
      },
    });
  } catch (e) {
    throw fail('RG2001', 'network error fetching ' + repo + ' (' + e.message + ')',
      'check your connection; `mz i rg update` refreshes caches');
  }
  if (res.ok) return { text: await res.text(), source: apiUrl };
  if (res.status === 401 || res.status === 403 || (!auth && res.status === 404)) {
    throw fail('RG3001',
      'registry "' + repo + '" is not accessible (HTTP ' + res.status + (auth ? ' with token' : '') + ')',
      'if the repository is private: export GITHUB_TOKEN=<token with repo read access>, ' +
      'or put {"github": "<token>"} in ~/.mozhi/auth.json (chmod 600). ' +
      'Tokens are read from the environment / that file only — never stored in any repository.');
  }
  throw fail('RG2004', 'no file ' + clean + ' in ' + repo + ' (branch ' + branch + '; HTTP ' + res.status + ')',
    'registries carry mozhi-registry.json at the repo root or the --path subdirectory');
}

function readLocalFile(dir, subpath, rel, what) {
  const base = path.resolve(dir, subpath || '');
  const target = path.resolve(base, rel);
  if (target !== base && !target.startsWith(base + path.sep)) {
    throw fail('RG2003', what + ' escapes the registry directory: ' + rel,
      'registry entries must use paths inside the registry');
  }
  if (!fs.existsSync(target) || !fs.statSync(target).isFile()) {
    throw fail('RG2004', 'no ' + what + ' at ' + target,
      'local registries carry mozhi-registry.json in the given directory');
  }
  return { text: fs.readFileSync(target, 'utf8'), source: target };
}

function readLocalManifest(dir, subpath) {
  for (const n of MANIFEST_NAMES) {
    try {
      return readLocalFile(dir, subpath, n, 'registry manifest');
    } catch (e) {
      if (n === MANIFEST_NAMES[MANIFEST_NAMES.length - 1]) throw e;
    }
  }
  throw fail('RG2004', 'no registry manifest found in ' + dir);
}

async function fetchUrlManifest(url, timeoutMs = TIMEOUT_MS) {
  const base = url.replace(/\/+$/, '');
  let networkErr = null;
  for (const n of MANIFEST_NAMES) {
    const u = base + '/' + n;
    let res;
    try {
      res = await fetch(u, { signal: AbortSignal.timeout(timeoutMs), headers: { 'user-agent': UA } });
    } catch (e) {
      throw fail('RG2001', 'network error fetching ' + u + ' (' + e.message + ')',
        'check the URL and your connection');
    }
    if (res.ok) return { text: await res.text(), source: u };
    if (res.status !== 404) {
      throw fail('RG2001', 'registry fetch failed (HTTP ' + res.status + '): ' + u,
        'the server responded, but not with a manifest');
    }
  }
  throw fail('RG2004', 'no registry manifest at ' + base,
    'URL registries must serve mozhi-registry.json (' + MANIFEST_NAMES.join(' / ') + ' accepted)');
}

/* Validate a registry manifest. Returns {packages, count, registry}. */
function validateManifest(text, source) {
  let data;
  try {
    data = JSON.parse(text);
  } catch (e) {
    throw fail('RG2002', 'registry manifest is not valid JSON: ' + source +
      ' (' + String(e.message).slice(0, 120) + ')',
      'the registry author must fix the file; `mz i rg update` re-fetches once it is valid');
  }
  const packages = Array.isArray(data) ? data
    : (data && typeof data === 'object' && Array.isArray(data.packages) ? data.packages : null);
  if (!packages) {
    throw fail('RG2003', 'registry manifest has no "packages" array: ' + source,
      'expected {"registry": "...", "packages": [ ... ]}');
  }
  if (packages.length > 10000) {
    throw fail('RG2003', 'registry manifest exceeds 10000 entries: ' + source);
  }
  const seen = new Map();
  const cleaned = [];
  for (let i = 0; i < packages.length; i++) {
    const p = packages[i];
    const where = source + ' packages[' + i + ']';
    if (!p || typeof p !== 'object' || Array.isArray(p)) {
      throw fail('RG2003', where + ' is not an object');
    }
    if (typeof p.name !== 'string' || !NAME_RE.test(p.name)) {
      throw fail('RG2003', where + ' ("' + String(p.name == null ? '' : p.name).slice(0, 40) +
        '") has an invalid or missing "name"',
        'package names must match ' + String(NAME_RE));
    }
    if (p.versions !== undefined) {
      if (!p.versions || typeof p.versions !== 'object' || Array.isArray(p.versions) ||
          !Object.keys(p.versions).length) {
        throw fail('RG2003', where + ' ("' + p.name + '") has an empty or invalid "versions" map');
      }
    } else if (typeof p.version !== 'string' || !p.version) {
      throw fail('RG2003', where + ' ("' + p.name + '") has no "version"');
    }
    if (!(p.repo || p.source || p.install || p.versions)) {
      throw fail('RG2003', where + ' ("' + p.name + '") has no distribution info',
        'each entry needs "repo", "source" or "install"');
    }
    if (p.keywords !== undefined && !Array.isArray(p.keywords)) {
      throw fail('RG2003', where + ' ("' + p.name + '") "keywords" must be an array');
    }
    if (seen.has(p.name)) {
      throw fail('RG2003', where + ' duplicates package name "' + p.name + '" (first seen at ' + seen.get(p.name) + ')');
    }
    seen.set(p.name, where);
    cleaned.push(p);
  }
  return { packages: cleaned, count: cleaned.length, registry: (data && data.registry) || null };
}

/* ---------------- per-registry cache ---------------- */

function cacheDir() {
  return path.join(os.homedir(), '.mozhi', 'cache', 'registries');
}

function safeName(n) {
  return String(n).replace(/[^A-Za-z0-9_.-]/g, '_');
}

function writeCache(name, text, source) {
  try {
    fs.mkdirSync(cacheDir(), { recursive: true });
    fs.writeFileSync(path.join(cacheDir(), safeName(name) + '.json'), text);
    fs.writeFileSync(path.join(cacheDir(), safeName(name) + '.meta.json'),
      JSON.stringify({ fetchedAt: new Date().toISOString(), source }, null, 2) + '\n');
  } catch { /* cache is best-effort */ }
}

function readCache(name) {
  try {
    const p = path.join(cacheDir(), safeName(name) + '.json');
    const text = fs.readFileSync(p, 'utf8');
    let meta = {};
    try { meta = JSON.parse(fs.readFileSync(path.join(cacheDir(), safeName(name) + '.meta.json'), 'utf8')); } catch { /* old cache */ }
    return { text, meta, path: p };
  } catch {
    return null;
  }
}

function clearCache(name) {
  try {
    fs.rmSync(path.join(cacheDir(), safeName(name) + '.json'), { force: true });
    fs.rmSync(path.join(cacheDir(), safeName(name) + '.meta.json'), { force: true });
  } catch { /* best-effort */ }
}

/* Load + validate one configured registry.
 * refresh=true  → network only (used by `rg update`)
 * refresh=false → network first, cached copy as fallback (offline installs) */
async function loadRegistry(cfg, { refresh = false, timeoutMs = TIMEOUT_MS } = {}) {
  const warn = [];
  const tryFetch = async () => {
    if (cfg.kind === 'github') {
      return await fetchRepoFile(cfg.repo, cfg.branch || 'main',
        (cfg.subpath ? cfg.subpath + '/' : '') + MANIFEST_NAMES[0], timeoutMs)
        .catch(async (e) => {
          if (e.rgCode === 'RG2004') {
            // try the alternate manifest name before giving up
            return await fetchRepoFile(cfg.repo, cfg.branch || 'main',
              (cfg.subpath ? cfg.subpath + '/' : '') + MANIFEST_NAMES[1], timeoutMs);
          }
          throw e;
        });
    }
    if (cfg.kind === 'local') return readLocalManifest(cfg.dir, cfg.subpath);
    if (cfg.kind === 'url') return await fetchUrlManifest(cfg.url, timeoutMs);
    throw fail('RG1001', 'registry "' + cfg.name + '" has unknown kind: ' + cfg.kind);
  };

  if (refresh) return { ...tryFetchRaw(await tryFetch()) };
  try {
    return { ...tryFetchRaw(await tryFetch()) };
  } catch (e) {
    const cached = readCache(cfg.name);
    if (cached) {
      try {
        const m = validateManifest(cached.text, 'cache: ' + cached.path);
        warn.push(cfg.name + ': using cached metadata from ' + cached.path +
          (cached.meta.fetchedAt ? ' (fetched ' + cached.meta.fetchedAt + ')' : ''));
        return { manifest: m, source: cached.path, fromCache: true, warnings: warn };
      } catch { /* cache corrupt — report the original error */ }
    }
    throw e;
  }

  function tryFetchRaw(fetched) {
    const manifest = validateManifest(fetched.text, fetched.source);
    writeCache(cfg.name, fetched.text, fetched.source);
    return { manifest, source: fetched.source, fromCache: false, warnings: warn };
  }
}

/* ---------------- add / remove / list / update / search --------------- */

/* Parse an `rg add` spec into a registry descriptor. */
function parseSpec(spec) {
  if (/^https?:\/\//i.test(spec)) {
    return { kind: 'url', url: spec.replace(/\/+$/, '') };
  }
  if (spec.startsWith('file://')) {
    const dir = spec.slice('file://'.length);
    if (!fs.existsSync(dir)) throw fail('RG1001', 'file:// path does not exist: ' + dir);
    return { kind: 'local', dir: path.resolve(dir) };
  }
  // explicit local paths win (./dir, /abs/dir, ../dir)
  if (/^(\.\/|\.\.\/|\/)/.test(spec) || fs.existsSync(spec)) {
    const abs = path.resolve(spec);
    if (!fs.existsSync(abs) || !fs.statSync(abs).isDirectory()) {
      throw fail('RG1001', 'local registry path is not a directory: ' + spec,
        'GitHub registries use the <user>/<repo> form');
    }
    return { kind: 'local', dir: abs };
  }
  if (REPO_RE.test(spec)) return { kind: 'github', repo: spec };
  throw fail('RG1001', 'invalid registry spec: ' + spec,
    'use <user>/<repo> (GitHub), https://... (URL) or a local directory path');
}

function registrySourceLabel(cfg) {
  if (cfg.kind === 'github') {
    return cfg.repo + '@' + (cfg.branch || 'main') + (cfg.subpath ? '/' + cfg.subpath : '');
  }
  if (cfg.kind === 'url') return cfg.url;
  return cfg.dir;
}

async function addRegistry(spec, flags = {}) {
  const parsed = parseSpec(spec);
  let name = flags.name || null;
  if (!name) {
    if (parsed.kind === 'github') name = parsed.repo.split('/')[1];
    else if (parsed.kind === 'url') name = parsed.url.split('/').filter(Boolean).pop() || null;
    else name = path.basename(parsed.dir);
  }
  if (!name || !NAME_RE.test(name)) {
    throw fail('RG1001', 'cannot derive a valid registry name from ' + spec + ' — pass --name <name>',
      'registry names must match ' + String(NAME_RE));
  }
  const cfg = {
    name,
    kind: parsed.kind,
    ...(parsed.kind === 'github' ? { repo: parsed.repo, branch: flags.branch || 'main' } : {}),
    ...(parsed.kind === 'url' ? { url: parsed.url } : {}),
    ...(parsed.kind === 'local' ? { dir: parsed.dir } : {}),
    ...(flags.path ? { subpath: String(flags.path).replace(/^\/+|\/+$/g, '') } : {}),
    ...(flags.private_ ? { private: true } : {}),
    added: new Date().toISOString(),
  };

  const existing = loadConfig();
  const dupName = existing.registries.find((r) => r.name === name);
  if (dupName) {
    throw fail('RG1002', 'a registry named "' + name + '" is already configured (' + registrySourceLabel(dupName) + ')',
      'remove it first: mz i rg remove ' + name + (dupName.name !== name ? '' : ' — or rename with --name'));
  }
  const label = registrySourceLabel(cfg);
  const dupSrc = existing.registries.find((r) => registrySourceLabel(r) === label);
  if (dupSrc) {
    throw fail('RG1002', 'this registry source is already configured as "' + dupSrc.name + '"',
      'remove it first: mz i rg remove ' + dupSrc.name);
  }

  // fail fast: a registry that cannot be loaded is not added
  const loaded = await loadRegistry(cfg, { refresh: true, timeoutMs: 12000 });
  existing.registries.push(cfg);
  saveConfig(existing);
  return {
    name,
    kind: cfg.kind,
    source: loaded.source,
    packages: loaded.manifest.count,
    manifestName: loaded.manifest.registry || null,
  };
}

/* Installed packages that came from a given registry: pkg-dir origins
 * (ORIGIN_FILE) plus the libs ledger used by registry-relative installs. */
function installedFrom(name, cfg) {
  const pkgman = require('./pkgman');
  const hits = [];
  for (const row of pkgman.listInstalled()) {
    const info = pkgman.info(row.name);
    const o = info && info.origin ? info.origin : null;
    if (o && (o.registry === name ||
        (cfg && cfg.kind === 'github' && o.kind === 'git' && o.repo === cfg.repo))) {
      hits.push(row.name);
    }
  }
  // registry-relative packages live in the libs ledger, not ORIGIN_FILE
  try {
    const ledger = pkgman.libsLedgerRead(true);
    for (const [ledgerName, rec] of Object.entries(ledger)) {
      if (rec && rec.registry === name) hits.push(ledgerName);
    }
  } catch { /* no ledger */ }
  return [...new Set(hits)];
}

async function removeRegistry(name, flags = {}) {
  const cfgAll = loadConfig();
  const idx = cfgAll.registries.findIndex((r) => r.name === name ||
    registrySourceLabel(r) === name);
  if (idx === -1) {
    throw fail('RG1003', 'no registry named "' + name + '" is configured',
      'list the configured registries: mz i rg list');
  }
  const cfg = cfgAll.registries[idx];
  const users = installedFrom(cfg.name, cfg);
  if (users.length && !flags.force) {
    throw fail('RG4001',
      'registry "' + cfg.name + '" cannot be removed — packages installed from it: ' + users.join(', '),
      'uninstall them first (mz uninstall <pkg>), or use --force to keep the packages but forget the registry');
  }
  cfgAll.registries.splice(idx, 1);
  saveConfig(cfgAll);
  clearCache(cfg.name);
  return { name: cfg.name, source: registrySourceLabel(cfg), forcedWithPackages: users.length ? users : null };
}

function listRows() {
  const rows = [{
    name: 'mozhi (default)',
    kind: 'default',
    source: DEFAULT_REGISTRY_URL,
    cache: null,
  }];
  for (const cfg of loadConfig().registries) {
    const cached = readCache(cfg.name);
    let cacheInfo = null;
    if (cached) {
      try {
        cacheInfo = {
          fetchedAt: cached.meta.fetchedAt || null,
          packages: validateManifest(cached.text, cached.path).count,
        };
      } catch {
        cacheInfo = { fetchedAt: cached.meta.fetchedAt || null, packages: null, corrupt: true };
      }
    }
    rows.push({
      name: cfg.name,
      kind: cfg.kind,
      source: registrySourceLabel(cfg),
      cache: cacheInfo,
      private: !!cfg.private,
    });
  }
  return rows;
}

function listCmd() {
  const rows = listRows();
  out('configured registries (' + (rows.length - 1) + ' added + default):');
  for (const r of rows) {
    let line = '  ' + r.name + '  [' + r.kind + ']  ' + r.source;
    if (r.cache) {
      line += '  (cached ' + (r.cache.packages === null ? '?' : r.cache.packages) + ' pkgs' +
        (r.cache.fetchedAt ? ', ' + r.cache.fetchedAt : '') + ')';
    } else if (r.kind !== 'default') {
      line += '  (no cache yet — run: mz i rg update)';
    }
    out(line);
  }
  return rows;
}

async function updateCmd(name) {
  const targets = loadConfig().registries.filter((r) => !name || r.name === name);
  if (name && !targets.length) {
    throw fail('RG1003', 'no registry named "' + name + '" is configured',
      'list the configured registries: mz i rg list');
  }
  let failed = 0;
  // default registry first (fetchRegistry already refreshes its cache)
  try {
    const { registry, source } = await reg.fetchRegistry();
    out('updated: mozhi (default)  — ' + registry.packages.length + ' packages  (' + source + ')');
  } catch (e) {
    failed++;
    err('failed:  mozhi (default)  — ' + e.message);
  }
  for (const cfg of targets) {
    try {
      const loaded = await loadRegistry(cfg, { refresh: true });
      out('updated: ' + cfg.name + '  — ' + loaded.manifest.count + ' packages  (' + loaded.source + ')');
    } catch (e) {
      failed++;
      err('failed:  ' + cfg.name + '  — ' + renderError(e));
    }
  }
  if (failed) {
    err(failed + ' registry update(s) failed — cached metadata is still used for installs');
    return 1;
  }
  return 0;
}

/* Search across the default registry + every configured registry.
 * Cached metadata keeps search working offline; unreachable registries
 * without a cache are reported but do not abort the whole search. */
async function searchCmd(query) {
  const groups = [];
  const failures = [];
  try {
    const { registry, source } = await reg.fetchRegistry();
    groups.push({ name: 'mozhi (default)', source, registry });
  } catch (e) {
    failures.push('mozhi (default): ' + e.message);
  }
  for (const cfg of loadConfig().registries) {
    try {
      const loaded = await loadRegistry(cfg, { refresh: false });
      groups.push({ name: cfg.name, source: loaded.source, registry: loaded.manifest, cached: loaded.fromCache });
      for (const w of loaded.warnings || []) err('mz: note: ' + w);
    } catch (e) {
      failures.push(cfg.name + ': ' + renderError(e));
    }
  }
  if (!groups.length) {
    err('mz: error RG2001: no registry could be reached:');
    for (const f of failures) err('  ' + f);
    return 1;
  }
  let hits = 0;
  for (const g of groups) {
    const found = reg.searchPackages(g.registry, query);
    if (!found.length) continue;
    hits += found.length;
    out('registry ' + g.name + (g.cached ? ' (cache)' : '') + ' — ' + g.source + ':');
    for (const p of found) {
      const ver = p.version ? 'v' + p.version : '(' + Object.keys(p.versions || {}).length + ' versions)';
      out('  ' + p.name + '  ' + ver + (p.description ? '  — ' + p.description : ''));
    }
    out('');
  }
  for (const f of failures) err('mz: note: registry unreachable: ' + f);
  if (!hits) {
    out('(no matches for "' + query + '")');
    out('  add more registries:  mz i rg add <user>/<repo>');
  } else {
    out(hits + ' match(es) across ' + groups.length + ' registry(ies)');
  }
  return 0;
}

/* ---------------- install integration ---------------- */

/* Look up a package across every configured registry (default registry is
 * handled by pkgman first). Returns {entry, registry} for the first hit or
 * null. When registries fail to load they are collected into
 * errors[] so the caller can surface real causes. */
async function resolveForInstall(name) {
  const cfgAll = loadConfig();
  const errors = [];
  for (const cfg of cfgAll.registries) {
    try {
      const loaded = await loadRegistry(cfg, { refresh: false });
      const entry = reg.findPackage(loaded.manifest, name);
      for (const w of loaded.warnings || []) err('mz: note: ' + w);
      if (entry) {
        return {
          entry: { ...entry, _registry: { ...cfg } },
          registry: cfg,
          source: loaded.source,
        };
      }
    } catch (e) {
      errors.push(cfg.name + ': ' + renderError(e));
    }
  }
  if (errors.length && errors.length === cfgAll.registries.length) {
    throw fail('RG2001', 'no configured registry could be reached:\n  ' + errors.join('\n  '),
      '`mz i rg update` refreshes cached metadata so installs work offline');
  }
  return null;
}

/* ---------------- router ---------------- */

function rgUsage() {
  out('usage: mz i rg <command>');
  out('  mz i rg                       show this help + the configured registries');
  out('  mz i rg add <user>/<repo>     register a GitHub-hosted registry');
  out('      aliases: mz add rg <user>/<repo>   ·  also accepts https://... and ./local/dir');
  out('      options: --branch <b> (default main) · --path <sub/dir> · --name <alias>');
  out('  mz i rg list                  list configured registries (alias: mz rg list)');
  out('  mz i rg remove <name>         safely remove a registry (--force overrides)');
  out('  mz i rg update [name]         refresh registry metadata caches');
  out('  mz i rg search <pkg>          search packages across all registries');
  out('');
  out('config:  ' + configPath());
  out('auth:    $GITHUB_TOKEN (or $MOZHI_GH_TOKEN / $GH_TOKEN, or ~/.mozhi/auth.json chmod 600)');
  out('         tokens are never written to source files, config files or commits');
  out('cache:   ' + cacheDir());
}

async function runRg(args, opts = {}) {
  const flags = { branch: 'main', path: '', name: null, force: false };
  const pos = [];
  for (let i = 0; i < args.length; i++) {
    const a = args[i];
    if (a === '--branch' || a === '-b') flags.branch = args[++i] || 'main';
    else if (a === '--path') flags.path = args[++i] || '';
    else if (a === '--name') flags.name = args[++i] || null;
    else if (a === '--force') flags.force = true;
    else if (a === '--private') flags.private_ = true;
    else pos.push(a);
  }
  const sub = pos[0] || 'help';
  try {
    switch (sub) {
      case 'help':
      case '--help':
      case '-h':
        rgUsage();
        out('');
        listCmd();
        return 0;
      case 'add': {
        const spec = pos[1];
        if (!spec) {
          throw fail('RG1001', '`rg add` needs a registry: <user>/<repo>, https://... or ./dir',
            'example: mz i rg add mozhi-cb/mzpkg');
        }
        const res = await addRegistry(spec, flags);
        out('registry added: ' + res.name + '  [' + res.kind + ']  — ' + res.packages + ' package(s)');
        out('  source: ' + res.source);
        out('  try:    mz i rg search <pkg>   ·   mz install <pkg>');
        return 0;
      }
      case 'list':
      case 'ls':
        listCmd();
        return 0;
      case 'remove':
      case 'rm': {
        const name = pos[1];
        if (!name) {
          throw fail('RG1001', '`rg remove` needs a registry name — see: mz i rg list');
        }
        const res = await removeRegistry(name, flags);
        out('registry removed: ' + res.name + '  (' + res.source + ')');
        if (res.forcedWithPackages) {
          out('  note: packages kept installed: ' + res.forcedWithPackages.join(', '));
        }
        return 0;
      }
      case 'update':
        return await updateCmd(pos[1] || null);
      case 'search': {
        const q = pos[1];
        if (q === undefined) {
          throw fail('RG1001', '`rg search` needs a query — example: mz i rg search Random');
        }
        return await searchCmd(q);
      }
      default:
        throw fail('RG1001', 'unknown rg subcommand: ' + sub,
          'subcommands: add <spec> · list · remove <name> · update [name] · search <pkg> · help');
    }
  } catch (e) {
    err(renderError(e));
    return 1;
  }
}

module.exports = {
  runRg,
  renderError,
  listRows,
  addRegistry,
  removeRegistry,
  resolveForInstall,
  loadRegistry,
  validateManifest,
  fetchRepoFile,
  githubToken,
  configPath,
  fail,
  DEFAULT_REGISTRY_URL,
};
