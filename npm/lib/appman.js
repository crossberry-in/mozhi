'use strict';
/*
 * Mozhi app platform — `mz app new|check|build|install|list|open|home|uninstall`.
 *
 * An "app" is a Mozhi project (mozhi.toml + entry .mz) with an [app]
 * identity section: reverse-DNS id, launcher icon, window kind. The
 * lifecycle mirrors Android's:
 *
 *   .mz sources  -- mz app build -->  <name>-<version>.pkg  -- install -->  ~/.mozhi/apps/<id>/
 *   launcher (mz app home) -- open --> full app window
 *
 * The .pkg is a plain zip (npm/lib/zip.js) containing mozhi.toml, the
 * bundled entry (produced by `mozhi build`), views/, public/, the icon and
 * a SHA-256 manifest. It is Mozhi's app format — not an Android APK.
 *
 * Honesty notes:
 *   - today the full window is a browser window (kind = "web"); the same
 *     .pkg format is what the future NoxOS v0.4 native launcher will
 *     install and open on-device;
 *   - nothing here pretends to be Android or to run on Android.
 */

const fs = require('fs');
const os = require('os');
const path = require('path');
const net = require('net');
const crypto = require('crypto');
const { spawn, spawnSync } = require('child_process');
const zip = require('./zip');
const pkgman = require('./pkgman');

const APP_ORIGIN_FILE = '.mozhi-app.json';
const DEFAULT_PORT = 8431;

/* ------------------------------------------------------------------ */
/* manifest                                                            */
/* ------------------------------------------------------------------ */

/* Lenient app-manifest reader: any `key = value` line wins for its key
 * regardless of section headers; values may be quoted or bare. Mirrors
 * the spirit of pkgman.parseManifest but tolerates unquoted numbers
 * (server.port must be a bare int for `mozhi dev`). */
function parseAppFields(text) {
  const fields = {};
  for (const rawLine of String(text).split(/\r?\n/)) {
    let stripped = '';
    let inQuote = false;
    for (const ch of rawLine) {
      if (ch === '"') inQuote = !inQuote;
      if (ch === '#' && !inQuote) break;
      stripped += ch;
    }
    const line = stripped.trim();
    if (!line || line.startsWith('[')) continue;
    const eq = line.indexOf('=');
    if (eq < 1) continue;
    const key = line.slice(0, eq).trim();
    let value = line.slice(eq + 1).trim();
    if (value.length >= 2 && value.startsWith('"') && value.endsWith('"')) {
      value = value.slice(1, -1);
    } else if (value.length >= 2 && value.startsWith("'") && value.endsWith("'")) {
      value = value.slice(1, -1);
    }
    if (!(key in fields)) fields[key] = value;
  }
  return fields;
}

const ID_RE = /^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$/;
const VERSION_RE = /^\d+\.\d+\.\d+$/;

function isPng(buf) {
  return Buffer.isBuffer(buf) && buf.length > 8 &&
    buf[0] === 0x89 && buf[1] === 0x50 && buf[2] === 0x4e && buf[3] === 0x47;
}

function appsRoot(global_ = true) {
  if (global_) return path.join(os.homedir(), '.mozhi', 'apps');
  return path.join(process.cwd(), '.mozhi', 'apps');
}

function findManifestFile(dir) {
  for (const m of pkgman.MANIFESTS) {
    const p = path.join(dir, m);
    if (fs.existsSync(p)) return p;
  }
  return null;
}

/* Load + validate an app directory. Throws with a clear message on any
 * structural problem. Returns { dir, manifestFile, text, fields, entry,
 * entryPath, iconRel, iconPath }. */
function loadAppDir(dir) {
  const abs = path.resolve(dir);
  const manifestFile = findManifestFile(abs);
  if (!manifestFile) {
    throw new Error('not an app directory (no ' + pkgman.MANIFESTS.join(' or ') + '): ' + abs);
  }
  const text = fs.readFileSync(manifestFile, 'utf8');
  const fields = parseAppFields(text);

  if (!fields.id) throw new Error(manifestFile + ': [app] section needs an `id` (reverse-DNS, e.g. in.crossberry.counter)');
  if (!ID_RE.test(fields.id)) {
    throw new Error(manifestFile + ': bad app id "' + fields.id + '" — want lowercase reverse-DNS like in.crossberry.counter');
  }
  if (!fields.name) throw new Error(manifestFile + ': [project] needs a `name`');
  if (fields.version && !VERSION_RE.test(fields.version)) {
    throw new Error(manifestFile + ': bad version "' + fields.version + '" — want x.y.z');
  }
  const entry = fields.entry || 'main.mz';
  const entryPath = path.join(abs, entry);
  if (!fs.existsSync(entryPath)) {
    throw new Error(manifestFile + ': entry "' + entry + '" not found in ' + abs);
  }
  const iconRel = fields.icon || 'public/icon.png';
  const iconPath = path.join(abs, iconRel);
  if (!fs.existsSync(iconPath)) {
    throw new Error(manifestFile + ': launcher icon "' + iconRel + '" not found in ' + abs);
  }
  if (!isPng(fs.readFileSync(iconPath))) {
    throw new Error(manifestFile + ': launcher icon "' + iconRel + '" is not a PNG');
  }
  const kind = (fields.kind || 'web').toLowerCase();
  if (!['web', 'terminal'].includes(kind)) {
    throw new Error(manifestFile + ': [app] kind must be "web" or "terminal" (got "' + kind + '")');
  }
  const mode = (fields.window || 'full').toLowerCase();
  if (!['full', 'windowed'].includes(mode)) {
    throw new Error(manifestFile + ': [app] window must be "full" or "windowed" (got "' + mode + '")');
  }
  return {
    dir: abs,
    manifestFile: path.basename(manifestFile),
    text,
    fields,
    entry,
    entryPath,
    iconRel,
    iconPath,
    kind,
    mode,
    label: fields.label || fields.name,
    version: fields.version || '0.0.0',
    port: parseInt(fields.port, 10) || DEFAULT_PORT,
  };
}

/* Same validation over an in-memory file map (zip contents). */
function validateAppFiles(files) {
  const prefix = pkgman.findManifestPrefix(files);
  let text = null;
  let manifestFile = null;
  for (const m of pkgman.MANIFESTS) {
    const f = files.get(prefix + m);
    if (f !== undefined) { text = f.toString('utf8'); manifestFile = m; break; }
  }
  if (text === null) {
    throw new Error('invalid .pkg: no ' + pkgman.MANIFESTS.join('/') + ' found');
  }
  const fields = parseAppFields(text);
  if (!fields.id || !ID_RE.test(fields.id)) {
    throw new Error('invalid .pkg: [app] id missing or not reverse-DNS');
  }
  if (!fields.name) throw new Error('invalid .pkg: [project] name missing');
  const entry = fields.entry || 'main.mz';
  if (!files.has(prefix + entry)) {
    throw new Error('invalid .pkg: entry "' + entry + '" missing');
  }
  const iconRel = fields.icon || 'public/icon.png';
  if (!isPng(files.get(prefix + iconRel))) {
    throw new Error('invalid .pkg: launcher icon "' + iconRel + '" missing or not a PNG');
  }
  /* verify the SHA-256 manifest if present */
  const manifestTxt = files.get(prefix + 'MANIFEST.txt');
  if (manifestTxt !== undefined) {
    for (const line of manifestTxt.toString('utf8').split('\n')) {
      const m = /^([0-9a-f]{64})  (.+)$/.exec(line.trim());
      if (!m) continue;
      const member = files.get(prefix + m[2]);
      if (!member) throw new Error('corrupt .pkg: MANIFEST lists missing file ' + m[2]);
      if (sha256(member) !== m[1]) {
        throw new Error('corrupt .pkg: checksum mismatch for ' + m[2]);
      }
    }
  }
  return { prefix, manifestFile, fields, entry, iconRel, label: fields.label || fields.name,
    version: fields.version || '0.0.0', kind: (fields.kind || 'web').toLowerCase(),
    mode: (fields.window || 'full').toLowerCase(), port: parseInt(fields.port, 10) || DEFAULT_PORT };
}

function sha256(buf) {
  return crypto.createHash('sha256').update(buf).digest('hex');
}

/* ------------------------------------------------------------------ */
/* scaffold: mz app new                                                */
/* ------------------------------------------------------------------ */

function fillTemplate(text, vars) {
  return text
    .replace(/{{name}}/g, vars.name)
    .replace(/{{id}}/g, vars.id)
    .replace(/{{label}}/g, vars.label)
    .replace(/{{port}}/g, String(vars.port));
}

function scaffoldApp(name, dir, opts = {}) {
  if (!/^[a-z][a-z0-9_-]*$/i.test(name)) {
    throw new Error('invalid app name "' + name + '" — use letters, digits, - and _ (starting with a letter)');
  }
  const root = path.resolve(dir || name);
  if (fs.existsSync(root)) {
    throw new Error('target directory already exists: ' + root);
  }
  const vars = {
    name,
    id: opts.id || 'app.' + name.toLowerCase().replace(/[^a-z0-9_]/g, '_'),
    label: opts.label || name.charAt(0).toUpperCase() + name.slice(1),
    port: opts.port || DEFAULT_PORT,
  };
  if (!ID_RE.test(vars.id)) {
    throw new Error('invalid app id "' + vars.id + '" — want lowercase reverse-DNS like in.crossberry.counter');
  }

  const templateDir = path.join(__dirname, 'app-template');
  let count = 0;
  const walk = (rel) => {
    for (const item of fs.readdirSync(path.join(templateDir, rel), { withFileTypes: true })) {
      const relPath = path.join(rel, item.name);
      if (item.isDirectory()) {
        fs.mkdirSync(path.join(root, relPath), { recursive: true });
        walk(relPath);
        continue;
      }
      const src = path.join(templateDir, relPath);
      const dst = path.join(root, relPath);
      if (item.name.endsWith('.png')) {
        fs.copyFileSync(src, dst);           // binary asset: copy as-is
      } else {
        fs.writeFileSync(dst, fillTemplate(fs.readFileSync(src, 'utf8'), vars));
      }
      count++;
    }
  };
  fs.mkdirSync(root, { recursive: true });
  walk('');
  return { root, vars, files: count };
}

/* ------------------------------------------------------------------ */
/* build: mz app build -> dist/<name>-<version>.pkg                    */
/* ------------------------------------------------------------------ */

function findInterpreterBinary() {
  if (process.env.MOZHI_BIN) return process.env.MOZHI_BIN;
  const fromPath = spawnSync('sh', ['-c', 'command -v mozhi || command -v mz'], { encoding: 'utf8' });
  if (fromPath.status === 0 && fromPath.stdout.trim()) return fromPath.stdout.trim();
  const arch = process.arch === 'x64' ? 'x86_64' : process.arch;
  const bundled = path.join(__dirname, '..', 'bin', 'mozhi-' + process.platform + '-' + arch);
  if (fs.existsSync(bundled)) return bundled;
  return null;
}

function collectStaticFiles(app, files, rel) {
  const absDir = path.join(app.dir, rel);
  if (!fs.existsSync(absDir)) return;
  for (const item of fs.readdirSync(absDir, { withFileTypes: true })) {
    const relPath = rel ? rel + '/' + item.name : item.name;
    if (item.isDirectory()) {
      collectStaticFiles(app, files, relPath);
    } else {
      files.set(relPath, fs.readFileSync(path.join(app.dir, relPath)));
    }
  }
}

/* Everything an installed app needs at runtime: the UI surfaces
 * (views/, public/), app modules (src/, lib/) and the launcher icon. */
function collectAppFiles(app, files) {
  for (const dir of ['views', 'public', 'src', 'lib']) {
    collectStaticFiles(app, files, dir);
  }
}

function buildApp(dir) {
  const app = loadAppDir(dir);
  const bin = findInterpreterBinary();
  if (!bin) {
    throw new Error('mozhi interpreter not found (set MOZHI_BIN or install @crossberryweb/mozhi) — `mz app build` verifies with `mozhi build`');
  }
  /* 1. verify the project via the interpreter's own build (parses the
   * entry and resolves every import; also writes its own dist/ bundle
   * which we intentionally do NOT ship — the .pkg keeps the original
   * multi-file layout so module imports stay intact). */
  const r = spawnSync(bin, ['build', '--release'], { cwd: app.dir, encoding: 'utf8' });
  if (r.status !== 0) {
    const detail = (r.stderr || r.stdout || '').trim();
    throw new Error('app verification failed (mozhi build):\n' + detail);
  }

  /* 2. assemble the .pkg zip from the original sources */
  const distDir = path.join(app.dir, 'dist');
  fs.mkdirSync(distDir, { recursive: true });
  const files = new Map();
  files.set(app.manifestFile, fs.readFileSync(path.join(app.dir, app.manifestFile)));
  files.set(app.entry, fs.readFileSync(app.entryPath));
  collectAppFiles(app, files);
  files.set(app.iconRel, fs.readFileSync(app.iconPath));

  const lines = [
    '# ' + app.label + ' ' + app.version + ' — Mozhi app package manifest',
    '# id: ' + app.fields.id,
    '# format: <sha256>  <path>',
  ];
  for (const name of Array.from(files.keys()).sort()) {
    lines.push(sha256(files.get(name)) + '  ' + name);
  }
  files.set('MANIFEST.txt', Buffer.from(lines.join('\n') + '\n'));

  const outName = (app.fields.name || path.basename(app.dir)) + '-' + app.version + '.pkg';
  const outPath = path.join(distDir, outName);
  const buf = zip.writeZip(files);
  fs.writeFileSync(outPath, buf);
  return { out: outPath, name: (app.fields.name || path.basename(app.dir)), label: app.label, id: app.fields.id,
    version: app.version, count: files.size, sha256: sha256(buf), bytes: buf.length };
}

/* ------------------------------------------------------------------ */
/* install / list / uninstall                                          */
/* ------------------------------------------------------------------ */

function writeInstalled(files, prefix, meta, dest) {
  fs.mkdirSync(dest, { recursive: true });
  for (const [name, data] of files) {
    if (!name.startsWith(prefix)) continue;
    const rel = name.slice(prefix.length);
    if (!rel) continue;
    const dst = path.join(dest, rel);
    fs.mkdirSync(path.dirname(dst), { recursive: true });
    fs.writeFileSync(dst, data);
  }
  fs.writeFileSync(path.join(dest, APP_ORIGIN_FILE), JSON.stringify(meta, null, 2) + '\n');
}

function installApp(target, opts = {}) {
  const dest_root = appsRoot(opts.local !== undefined ? !opts.local : true);
  const abs = path.resolve(target);
  let files, metaSource;
  if (fs.existsSync(abs) && fs.statSync(abs).isDirectory()) {
    /* install straight from an app directory (dev shortcut) */
    const app = loadAppDir(abs);
    files = new Map();
    files.set(app.manifestFile, fs.readFileSync(path.join(app.dir, app.manifestFile)));
    files.set(app.entry, fs.readFileSync(app.entryPath));
    collectAppFiles(app, files);
    files.set(app.iconRel, fs.readFileSync(app.iconPath));
    const lines = ['# ' + app.label + ' ' + app.version + ' — Mozhi app package manifest', '# id: ' + app.fields.id, '# format: <sha256>  <path>'];
    for (const name of Array.from(files.keys()).sort()) lines.push(sha256(files.get(name)) + '  ' + name);
    files.set('MANIFEST.txt', Buffer.from(lines.join('\n') + '\n'));
    metaSource = 'directory ' + abs;
  } else if (fs.existsSync(abs)) {
    const raw = fs.readFileSync(abs);
    let pkgFiles;
    try {
      pkgFiles = zip.readZip(raw);
    } catch (e) {
      throw new Error('not a readable .pkg zip: ' + abs + ' (' + e.message + ')');
    }
    /* normalize through validation (also handles a single top-level dir) */
    const v = validateAppFiles(pkgFiles);
    files = new Map();
    for (const [name, data] of pkgFiles) files.set(name.startsWith(v.prefix) ? name.slice(v.prefix.length) : name, data);
    metaSource = 'package ' + abs;
  } else {
    throw new Error('no such .pkg or app directory: ' + abs);
  }

  const v = validateAppFiles(new Map(Array.from(files).map(([k, val]) => [k, val])));
  const dest = path.join(dest_root, v.fields.id);
  const meta = {
    id: v.fields.id,
    label: v.label,
    version: v.version,
    kind: v.kind,
    window: v.mode,
    source: metaSource,
    installedAt: new Date().toISOString(),
  };
  writeInstalled(files, '', meta, dest);
  return { dest, meta, root: dest_root };
}

function readInstalledDir(dir) {
  const mf = findManifestFile(dir);
  if (!mf) return null;
  const fields = parseAppFields(fs.readFileSync(mf, 'utf8'));
  if (!fields.id) return null;
  let meta = null;
  const origin = path.join(dir, APP_ORIGIN_FILE);
  if (fs.existsSync(origin)) {
    try { meta = JSON.parse(fs.readFileSync(origin, 'utf8')); } catch { meta = null; }
  }
  return {
    id: fields.id,
    label: fields.label || fields.name,
    version: fields.version || '0.0.0',
    kind: (fields.kind || 'web').toLowerCase(),
    window: (fields.window || 'full').toLowerCase(),
    path: dir,
    installedAt: meta ? meta.installedAt : null,
    source: meta ? meta.source : null,
  };
}

function listApps(opts = {}) {
  const roots = [];
  if (opts.local) {
    roots.push(appsRoot(false));
  } else {
    roots.push(appsRoot(true));
    roots.push(appsRoot(false));
  }
  const seen = new Set();
  const rows = [];
  for (const root of roots) {
    if (!fs.existsSync(root)) continue;
    for (const item of fs.readdirSync(root, { withFileTypes: true })) {
      if (!item.isDirectory() || seen.has(item.name)) continue;
      const info = readInstalledDir(path.join(root, item.name));
      if (info) { seen.add(item.name); rows.push(info); }
    }
  }
  rows.sort((a, b) => a.id.localeCompare(b.id));
  return rows;
}

function resolveApp(idOrDir, opts = {}) {
  const abs = path.resolve(idOrDir);
  if (fs.existsSync(abs) && findManifestFile(abs)) {
    return { appDir: abs, info: readInstalledDir(abs) };
  }
  for (const root of [appsRoot(true), appsRoot(false)]) {
    const candidate = path.join(root, idOrDir);
    if (fs.existsSync(candidate) && findManifestFile(candidate)) {
      return { appDir: candidate, info: readInstalledDir(candidate) };
    }
  }
  throw new Error('app not installed: ' + idOrDir + ' — install it first with `mz app install` (see `mz app list`)');
}

function uninstallApp(id, opts = {}) {
  const root = opts.local ? appsRoot(false) : appsRoot(true);
  const dest = path.join(root, id);
  if (!fs.existsSync(dest)) {
    throw new Error('not installed: ' + id + ' (looked in ' + root + ')');
  }
  if (!ID_RE.test(id)) throw new Error('refusing to remove: "' + id + '" is not a valid app id');
  fs.rmSync(dest, { recursive: true, force: true });
  return dest;
}

/* ------------------------------------------------------------------ */
/* open: launch the app in its full window                             */
/* ------------------------------------------------------------------ */

function waitPort(port, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  return new Promise((resolve, reject) => {
    const attempt = () => {
      const sock = net.connect({ port, host: '127.0.0.1' });
      sock.once('connect', () => { sock.destroy(); resolve(true); });
      sock.once('error', () => {
        sock.destroy();
        if (Date.now() > deadline) reject(new Error('app did not start listening on 127.0.0.1:' + port + ' within ' + (timeoutMs / 1000) + 's'));
        else setTimeout(attempt, 250);
      });
    };
    attempt();
  });
}

function openBrowser(url) {
  const plat = process.platform;
  try {
    if (plat === 'darwin') {
      spawnSync('open', [url], { stdio: 'ignore' });
      return true;
    }
    if (plat === 'win32') {
      spawnSync('cmd', ['/c', 'start', '', url], { stdio: 'ignore' });
      return true;
    }
    const r = spawnSync('xdg-open', [url], { stdio: 'ignore' });
    return r.status === 0;
  } catch {
    return false;
  }
}

/* Runs the app in the foreground. Resolves with the exit code when the
 * app process exits. kind=web waits for the port, then opens the window. */
async function openApp(idOrDir, opts = {}) {
  const { appDir, info } = resolveApp(idOrDir, opts);
  const app = loadAppDir(appDir);
  const bin = findInterpreterBinary();
  if (!bin) {
    throw new Error('mozhi interpreter not found (set MOZHI_BIN or install @crossberryweb/mozhi)');
  }
  const url = 'http://127.0.0.1:' + app.port + '/';
  let child;
  if (app.kind === 'web') {
    child = spawn(bin, ['run', app.entry], { cwd: appDir, stdio: 'inherit' });
    process.stdout.write('starting ' + app.label + ' (' + app.fields.id + ') ...\n');
    try {
      await waitPort(app.port, 15000);
    } catch (e) {
      child.kill('SIGTERM');
      throw e;
    }
    if (opts.noOpen) {
      process.stdout.write('app window ready (full): ' + url + '\n');
      process.stdout.write('serving in the foreground — press Ctrl+C to stop\n');
    } else {
      const opened = openBrowser(url);
      if (opened) {
        process.stdout.write('opened full app window: ' + url + '\n');
      } else {
        process.stdout.write('could not open a browser automatically — full app window at: ' + url + '\n');
      }
    }
  } else {
    child = spawn(bin, ['run', app.entry], { cwd: appDir, stdio: 'inherit' });
  }
  return await new Promise((resolve) => {
    child.on('exit', (code) => resolve(code === null ? 0 : code));
    child.on('error', () => resolve(1));
  });
}

/* ------------------------------------------------------------------ */
/* home: the launcher home screen                                      */
/* ------------------------------------------------------------------ */

const HOME_COLORS = [45, 61, 90, 97, 130, 166, 202, 213]; // ANSI 256-color codes

function colorFor(id) {
  let h = 0;
  for (const ch of String(id)) h = (h * 31 + ch.charCodeAt(0)) >>> 0;
  return HOME_COLORS[h % HOME_COLORS.length];
}

function monogram(label) {
  const word = String(label || '?').trim();
  return word.charAt(0).toUpperCase();
}

function homeScreen(rows) {
  const out = [];
  out.push('');
  out.push('  Mozhi Home                       apps: ' + rows.length);
  out.push('  ─────────────────────────────────────────────');
  if (!rows.length) {
    out.push('  no apps installed — create one with:');
    out.push('    mz app new my-app');
    out.push('    mz app install <my-app>.pkg   (or an app directory)');
    out.push('');
    return out.join('\n');
  }
  const COLS = 3;
  const W = 24;
  for (let i = 0; i < rows.length; i += COLS) {
    const chunk = rows.slice(i, i + COLS);
    const cells = chunk.map((r, j) => {
      const n = i + j + 1;
      const c = colorFor(r.id);
      return '\u001b[38;5;16m\u001b[48;5;' + c + 'm  ' +
        '\u001b[1m ' + monogram(r.label) + ' \u001b[22m' +
        ' '.repeat(Math.max(0, W - 8)) + '\u001b[0m';
    });
    out.push('  ' + cells.map((s) => padEnd(s, W + 20)).join(''));
    out.push('  ' + chunk.map((r, j) => padEnd('  ' + trunc(r.label, W - 4) + ' ', W)).join(''));
    out.push('  ' + chunk.map((r) => padEnd('  v' + r.version + ' · ' + r.kind, W)).join(''));
    out.push('');
  }
  out.push('  ─────────────────────────────────────────────');
  rows.forEach((r, j) => {
    out.push('  ' + (j + 1) + ') ' + padEnd(trunc(r.label, 22), 24) + padEnd(trunc(r.id, 34), 36) + r.path);
  });
  out.push('');
  return out.join('\n');
}

function padEnd(s, n) {
  s = String(s == null ? '' : s);
  /* strip ANSI escapes for width purposes */
  const plain = s.replace(/\u001b\[[0-9;]*m/g, '');
  return plain.length >= n ? s : s + ' '.repeat(n - plain.length);
}

function trunc(s, n) {
  s = String(s == null ? '' : s);
  return s.length > n ? s.slice(0, n - 1) + '…' : s;
}

/* Interactive launcher: prints the home screen and, on a TTY, waits for
 * a number to open that app in its full window. Returns exit code. */
async function home(opts = {}) {
  const render = () => homeScreen(listApps(opts));
  process.stdout.write(render());
  if (opts.noPrompt || !process.stdin.isTTY) return 0;
  const rows = () => listApps(opts);
  while (true) {
    const answer = await new Promise((resolve) => {
      process.stdout.write('type a number to open the app in its full window · r refresh · q quit\n> ');
      process.stdin.resume();
      process.stdin.setEncoding('utf8');
      process.stdin.once('data', (d) => {
        process.stdin.pause();
        resolve(String(d).trim());
      });
    });
    if (answer === 'q' || answer === 'quit' || answer === '') return 0;
    if (answer === 'r' || answer === 'refresh') { process.stdout.write(render()); continue; }
    const n = parseInt(answer, 10);
    const list = rows();
    if (!n || n < 1 || n > list.length) {
      process.stdout.write('no app number ' + answer + ' — try again\n');
      continue;
    }
    const code = await openApp(list[n - 1].id, opts);
    process.stdout.write('app closed (exit ' + code + ')\n');
    process.stdout.write(render());
  }
}

module.exports = {
  appsRoot, parseAppFields, loadAppDir, validateAppFiles, scaffoldApp,
  checkAppDir: loadAppDir, buildApp, installApp, listApps, resolveApp,
  uninstallApp, openApp, home, homeScreen, findInterpreterBinary,
  APP_ORIGIN_FILE, DEFAULT_PORT,
};
