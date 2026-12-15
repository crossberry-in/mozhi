'use strict';
/*
 * Mozhi package manager CLI — `mz install|uninstall|list|search|pkg`.
 *
 * Invoked from bin/mozhi.js before any interpreter passthrough, so these
 * subcommands work for both the `mozhi` and `mz` commands.
 */

const fs = require('fs');
const path = require('path');
const { spawnSync } = require('child_process');
const pkgman = require('./pkgman');
const scaffold = require('./scaffold');
const reg = require('./registry');
const rg = require('./rg');
const publish = require('./publish');
const appman = require('./appman');

function out(msg) {
  try { process.stdout.write(msg + '\n'); } catch { /* closed pipe (e.g. `| head`) */ }
}
function err(msg) {
  try { process.stderr.write(msg + '\n'); } catch { /* closed pipe */ }
}

function pad(s, n) {
  s = String(s == null ? '' : s);
  return s.length >= n ? s : s + ' '.repeat(n - s.length);
}

function usage() {
  out('usage:');
  out('  mz install <name>              install a package from the Mozhi registry (resolves dependencies)');
  out('  mz i <pkg>                     alias for install (mz i rg = registry manager)');
  out('  mz install <name>@<tag>        install a specific release tag/version');
  out('  mz install nx:<name>           install explicitly from NxMirror (also used for unknown registry names)');
  out('  mz install nx:<name>@<version> pin an exact NxMirror version');
  out('  mz install @user/repo          install from any Git repo release');
  out('  mz install @user/repo@tag      install a specific repo release tag');
  out('  mz install ./pkg.mz.pkg.zip    install from a local package zip');
  out('  mz install ./pkgdir            install from a local package directory');
  out('  mz uninstall <name>            remove an installed package');
  out('  mz list                        list installed packages');
  out('  mz search [query]              search the package registry');
  out('');
  out('registries (multi-registry manager):');
  out('  mz i rg                        help + configured registries');
  out('  mz i rg add <user>/<repo>      register a GitHub-hosted registry (also https://... or ./dir)');
  out('  mz add rg <user>/<repo>        same as `mz i rg add`');
  out('  mz rg list                     same as `mz i rg list`');
  out('  mz i rg remove <name>          safely remove a registry (--force overrides)');
  out('  mz i rg update                 refresh registry metadata caches');
  out('  mz i rg search <pkg>           search packages across all registries');
  out('  mz run <url>                   run a remote .mz/.mzx file (streamed, any size)');
  out('  mz pkg init [name|dir]         scaffold a new package (with release workflow)');
  out('  mz pkg check [dir]             verify a package directory structure');
  out('  mz pkg build [dir]             build <name>.mz.pkg.zip from a package dir');
  out('  mz pkg test [dir]              run the package test suite (tests/)');
  out('  mz pkg info [dir|name]         show manifest, origin and dependency info');
  out('  mz pkg install <spec>          same as mz install');
  out('  mz pkg search [query]          same as mz search');
  out('  mz pkg update [name]           update installed packages to the newest release');
  out('  mz pkg remove <name>           same as mz uninstall');
  out('  mz pkg publish [dir]           release the package (GitHub release + checksums)');
  out('  mz pkg new <name>              same as mz pkg init <name>');
  out('  mz pkg zip [dir]               same as mz pkg build');
  out('');
  out('apps (the app platform — like Kotlin -> APK, but for .mz):');
  out('  mz app new <name>              scaffold an app project (id, icon, window)');
  out('  mz app check [dir]             verify app structure (manifest, entry, icon)');
  out('  mz app build [dir]             verify + bundle + dist/<name>-<version>.pkg');
  out('  mz app install <file.pkg|dir>  install into the launcher (~/.mozhi/apps/<id>/)');
  out('  mz app list                    list installed apps');
  out('  mz app open <id|dir>           start the app and open its full window');
  out('  mz app home                    launcher home screen (pick an app to open)');
  out('  mz app uninstall <id>          remove an installed app');
  out('');
  out('options:');
  out('  --local                        install into ./.mozhi/pkg instead of ~/.mozhi/pkg');
  out('  --native                       (pkg build/publish) build the manifest-declared native tool first');
  out('  --no-deps                      skip installing declared dependencies');
  out('  --dry-run                      (publish) validate and report without releasing');
  out('  --allow-dirty                  (publish) release even with uncommitted changes');
  out('');
  out('package layout: mozhi.toml (or legacy package.toml) + src/mod.mz; releases carry <name>.mz.pkg.zip');
  out('registry: ' + reg.DEFAULT_REGISTRY_URL);
  out('fallback: ' + require('./nxmirror').DEFAULT_URL + ' (NxMirror)');
}

function shortInstallHelp() {
  err("mz: 'install' needs a package argument");
  err('  mz install <name>            # from the Mozhi registry');
  err('  mz install @user/repo        # from any Git repo');
  err('  mz install ./pkg.mz.pkg.zip  # from a local zip');
}

async function cmdInstall(args, opts) {
  if (args[0] === 'rg') { // `mz i rg <sub>` / `mz add rg <spec>` (implicit `rg add`)
    const RG_SUBS = new Set(['add', 'list', 'ls', 'remove', 'rm', 'update', 'search', 'help', '--help', '-h']);
    const rest = args.slice(1);
    if (rest.length && !RG_SUBS.has(rest[0])) return rg.runRg(['add', ...rest], opts);
    return rg.runRg(rest, opts);
  }
  if (!args.length) { shortInstallHelp(); return 1; }
  const spec = args[0];
  out('installing ' + spec + ' ...');
  const res = await pkgman.install(spec, opts);
  const m = res.manifest || {};
  out('');
  out('  installed: ' + (m.name || spec) + (m.version ? ' v' + m.version : ''));
  if (m.description) out('  ' + m.description);
  out('  location:  ' + res.dest);
  if (res.release) out('  release:   ' + res.release.tag_name + ' (' + res.asset.name + ')');
  out('');
  out("  import it: import " + (m.name || spec));
  return 0;
}

async function cmdUninstall(args, opts) {
  if (!args.length) { err("mz: 'uninstall' needs a package name"); return 1; }
  const removed = pkgman.uninstall(args[0], opts);
  for (const r of removed) out('removed: ' + r);
  return 0;
}

function trunc(s, n) {
  s = String(s == null ? '' : s);
  return s.length > n ? s.slice(0, n - 1) + '…' : s;
}

function cmdList() {
  const rows = pkgman.listInstalled();
  if (!rows.length) {
    out('no packages installed — try: mz search  or  mz install <name>');
    return 0;
  }
  out(pad('NAME', 20) + pad('VERSION', 12) + pad('SOURCE', 34) + 'PATH');
  for (const r of rows) {
    out(pad(trunc(r.name, 19), 20) + pad(r.version || '-', 12) + pad(trunc(r.source, 33), 34) + r.path);
  }
  return 0;
}

async function cmdSearch(args) {
  const { registry, source } = await reg.fetchRegistry();
  const q = args[0] || '';
  const hits = reg.searchPackages(registry, q);
  out('registry packages (' + (q ? 'matching "' + q + '"' : 'all') + ') — source: ' + source);
  out('');
  for (const p of hits) {
    const versions = p.versions ? Object.keys(p.versions).length + ' version(s)' : 'v' + (p.version || '?');
    const dist = p.repo ? p.repo : 'mozhi-doc libs';
    out('  ' + pad(p.name, 20) + pad(versions, 16) + pad(dist, 34));
    if (p.description) out('  ' + pad('', 20) + p.description);
  }
  if (!hits.length) {
    out('  (no matches)');
    out('  hint: mz i rg search <query> also searches registries added with `mz i rg add`');
  }
  return 0;
}

/* Locate the interpreter binary for mz pkg test: the launcher env var
 * wins, then PATH, then the bundled bin/ copy. */
function findMozhiBinary() {
  if (process.env.MOZHI_BIN) return process.env.MOZHI_BIN;
  const fromPath = spawnSync('sh', ['-c', 'command -v mozhi || command -v mz'], { encoding: 'utf8' });
  if (fromPath.status === 0 && fromPath.stdout.trim()) return fromPath.stdout.trim();
  const arch = process.arch === 'x64' ? 'x86_64' : process.arch;
  const bundled = path.join(__dirname, '..', 'bin', 'mozhi-' + process.platform + '-' + arch);
  if (fs.existsSync(bundled)) return bundled;
  return null;
}

/* Author-requested build only. Install never compiles or executes hooks. */
function buildNativePackage(dir) {
  dir = path.resolve(dir || '.');
  const mf = pkgman.MANIFESTS.map((m) => path.join(dir, m)).find((p) => fs.existsSync(p));
  if (!mf) throw new Error('native package build needs mozhi.toml');
  const manifest = pkgman.parseManifest(fs.readFileSync(mf, 'utf8'));
  if (!manifest.binary) throw new Error('native package build needs [package] binary = "dist/release/<tool>"');
  pkgman.validateBinaryPath(manifest.binary);
  const bin = findMozhiBinary();
  if (!bin) throw new Error('cannot find mozhi; set MOZHI_BIN for native builds');
  const result = spawnSync(bin, ['build', '--mode', 'native', '--release', '-o', manifest.binary], { cwd: dir, stdio: 'inherit' });
  if (result.error || result.status !== 0) throw new Error('native package build failed' + (result.error ? ': ' + result.error.message : ''));
}

function cmdPkgTest(args) {
  const dir = path.resolve(args[0] || '.');
  const mf = pkgman.MANIFESTS.map((m) => path.join(dir, m)).find((p) => fs.existsSync(p));
  if (!mf) {
    err('mz pkg test: no mozhi.toml/package.toml in ' + dir);
    return 1;
  }
  const manifest = pkgman.parseManifest(fs.readFileSync(mf, 'utf8'));
  const testsDir = path.join(dir, (manifest.test_dir || 'tests'));
  if (!fs.existsSync(testsDir)) {
    out('no tests/ directory — nothing to run');
    return 0;
  }
  const files = fs.readdirSync(testsDir).filter((f) => /\.test\.mz$/.test(f)).sort();
  if (!files.length) {
    out('no *.test.mz files in ' + testsDir + ' — nothing to run');
    return 0;
  }
  const bin = findMozhiBinary();
  if (!bin) {
    err('mz pkg test: cannot find a mozhi interpreter (set MOZHI_BIN or install @crossberryweb/mozhi)');
    return 1;
  }
  // Import path: test files import the package entry via relative path,
  // mirroring the scaffold layout (import <name> from "../src/mod.mz").
  let failed = 0;
  for (const f of files) {
    process.stdout.write('  ' + f + ' ');
    const r = spawnSync(bin, ['run', path.join(testsDir, f)], { cwd: dir, stdio: ['ignore', 'pipe', 'pipe'], encoding: 'utf8' });
    if (r.status === 0) {
      out('PASS');
    } else {
      failed++;
      out('FAIL');
      if (r.stdout) process.stdout.write(r.stdout + '\n');
      if (r.stderr) process.stderr.write(r.stderr + '\n');
    }
  }
  out('');
  out((files.length - failed) + ' passed, ' + failed + ' failed');
  return failed ? 1 : 0;
}

function cmdPkgInfo(args) {
  const target = args[0] || '.';
  // 1. as a directory
  const abs = path.resolve(target);
  if (fs.existsSync(abs) && fs.statSync(abs).isDirectory()) {
    const mf = pkgman.MANIFESTS.map((m) => path.join(abs, m)).find((p) => fs.existsSync(p));
    if (mf) {
      const manifest = pkgman.parseManifest(fs.readFileSync(mf, 'utf8'));
      out(pad('name', 14) + (manifest.name || '-'));
      out(pad('version', 14) + (manifest.version || '-'));
      out(pad('description', 14) + (manifest.description || '-'));
      out(pad('license', 14) + (manifest.license || '-'));
      out(pad('entry', 14) + (manifest.entry || '-'));
      out(pad('manifest', 14) + path.basename(mf));
      const deps = manifest.dependencies || {};
      const names = Object.keys(deps);
      out(pad('dependencies', 14) + (names.length ? names.map((n) => n + ' ' + (deps[n] || '*')).join(', ') : '(none)'));
      return 0;
    }
  }
  // 2. as an installed package name
  const info = pkgman.info(target);
  if (!info) {
    err('mz pkg info: "' + target + '" is neither a package directory nor an installed package');
    return 1;
  }
  out(pad('name', 14) + info.name);
  out(pad('version', 14) + (info.version || '-'));
  out(pad('installed at', 14) + info.path);
  out(pad('source', 14) + info.source);
  if (info.installedAt) out(pad('installed on', 14) + info.installedAt);
  if (info.manifest) {
    out(pad('manifest', 14) + (info.manifestFile || '-'));
    const deps = info.manifest.dependencies || {};
    const names = Object.keys(deps);
    out(pad('dependencies', 14) + (names.length ? names.map((n) => n + ' ' + (deps[n] || '*')).join(', ') : '(none)'));
    if (info.manifest.description) out(pad('description', 14) + info.manifest.description);
  }
  return 0;
}

async function cmdPkgUpdate(args, opts) {
  const name = args[0] || null;
  out('updating ' + (name || 'all installed packages') + ' ...');
  const results = await pkgman.update(name, opts);
  let changed = 0;
  for (const r of results) {
    if (r.changed) {
      changed++;
      out('  updated: ' + r.name + ' ' + (r.from || '?') + ' -> ' + (r.to || '?'));
    } else {
      out('  current: ' + r.name + ' ' + (r.to || '?'));
    }
  }
  out(changed + ' updated, ' + (results.length - changed) + ' already current');
  return 0;
}

async function cmdPkgPublish(args, opts) {
  if (opts.native) buildNativePackage(args[0]);
  const dir = args[0] || '.';
  const res = await publish.publishDir(dir, { dryRun: !!opts.dryRun, allowDirty: !!opts.allowDirty });
  if (res.dryRun) {
    out('dry run — package is publishable:');
    out('  repo:      ' + res.repo);
    out('  tag:       ' + res.tag);
    out('  artifact:  ' + res.zipName + ' (' + res.size + ' bytes, ' + res.files + ' files)');
    out('  sha256:    ' + res.sha256);
    out('  run without --dry-run to create the GitHub release');
    return 0;
  }
  out('published ' + res.manifest.name + ' v' + res.manifest.version + ':');
  out('  release:   ' + (res.releaseUrl || res.repo + ' tag ' + res.tag));
  out('  artifact:  ' + res.zipName + ' (' + res.size + ' bytes)');
  out('  sha256:    ' + res.sha256);
  out('  verified:  re-downloaded and checksum-matched');
  out('');
  out('to list it in the public registry, open a PR adding this entry to mozhi-registry.json:');
  out(JSON.stringify(res.registryEntry, null, 2));
  return 0;
}

function cmdPkg(args, opts = {}) {
  const sub = args[0] || 'help';
  if (sub === 'new' || sub === 'init') {
    const name = args[1];
    if (!name) { err("mz: 'pkg " + sub + "' needs a package name — usage: mz pkg " + sub + " <name> [dir]"); return 1; }
    const res = scaffold.scaffold(name, args[2]);
    out('created package ' + name + ' in ' + res.root + ' (' + res.files + ' files)');
    out('');
    out('  next steps:');
    out('    cd ' + name);
    out('    mz pkg test                 # run the sample test');
    out('    mz pkg check                # verify structure');
    out('    git init && git add -A && git commit -m "initial import"');
    out('    git remote add origin git@github.com:<you>/' + name + '.git && git push -u origin main');
    out('    git tag v0.1.0 && git push origin v0.1.0   # auto-release workflow builds the zip');
    out('    or release directly:  GITHUB_TOKEN=... mz pkg publish');
    out('');
    out('  others install it with: mz install @<you>/' + name);
    return 0;
  }
  if (sub === 'check') {
    const info = pkgman.checkDir(args[1] || '.');
    out('package structure OK: ' + info.manifest.name +
        (info.manifest.version ? ' v' + info.manifest.version : '') +
        ' — entry: ' + info.manifest.entry + ' (' + info.files + ' files, manifest: ' + info.manifestFile + ')');
    if (!info.manifest.version) {
      err('mz: warning: manifest has no version field');
    }
    const depNames = Object.keys(info.manifest.dependencies || {});
    if (depNames.length) {
      out('dependencies: ' + depNames.map((n) => n + ' ' + info.manifest.dependencies[n]).join(', '));
    }
    return 0;
  }
  if (sub === 'zip' || sub === 'build') {
    if (opts.native) buildNativePackage(args[1]);
    const res = pkgman.zipDir(args[1] || '.');
    out('built ' + res.out + ' (' + res.name + (res.version ? ' v' + res.version : '') + ', ' + res.count + ' files)');
    out('sha256: ' + res.sha256);
    out('attach it to a GitHub release, let the release workflow do it on tag push, or run: mz pkg publish');
    return 0;
  }
  if (sub === 'test') {
    return cmdPkgTest(args.slice(1));
  }
  if (sub === 'info') {
    return cmdPkgInfo(args.slice(1));
  }
  return null; // handled by async router (install/search/update/remove/publish)
}

/* -------- mz app ... -------- */

function cmdAppSync(args, opts) {
  const sub = args[0] || 'help';
  if (sub === 'new') {
    const rest2 = args.slice(1);
    const flagVals = { '--id': undefined, '--label': undefined, '--port': undefined };
    const positionals = [];
    for (let i = 0; i < rest2.length; i++) {
      if (rest2[i] in flagVals) {
        flagVals[rest2[i]] = rest2[i + 1];
        i++;
      } else {
        positionals.push(rest2[i]);
      }
    }
    const name = positionals[0];
    const dir = positionals[1];
    if (!name) { err("mz: 'app new' needs a name — usage: mz app new <name> [dir] [--id in.you.name] [--label 'My App']"); return 1; }
    const res = appman.scaffoldApp(name, dir, {
      id: flagVals['--id'],
      label: flagVals['--label'],
      port: flagVals['--port'] ? parseInt(flagVals['--port'], 10) : undefined,
    });
    out('created app ' + res.vars.label + ' (' + res.vars.id + ') in ' + res.root + ' (' + res.files + ' files)');
    out('');
    out('  next steps:');
    out('    cd ' + (path.relative(process.cwd(), res.root) || res.root));
    out('    mozhi dev                    # develop with live reload');
    out('    mozhi test                   # unit tests');
    out('    mz app build                 # release: dist/<name>-<version>.pkg');
    out('    mz app install dist/<name>-<version>.pkg');
    out('    mz app open ' + res.vars.id + '            # opens the full app window');
    out('    mz app home                  # launcher home screen');
    return 0;
  }
  if (sub === 'check') {
    const app = appman.checkAppDir(args[1] || '.');
    out('app structure OK: ' + app.label + ' (' + app.fields.id + ') v' + app.version +
        ' — entry: ' + app.entry + ', icon: ' + app.iconRel + ', window: ' + app.mode + '/' + app.kind);
    return 0;
  }
  if (sub === 'build') {
    const res = appman.buildApp(args[1] || '.');
    out('built ' + res.out);
    out('  app:     ' + res.label + ' (' + res.id + ') v' + res.version);
    out('  files:   ' + res.count + '  size: ' + res.bytes + ' bytes');
    out('  sha256:  ' + res.sha256);
    out('install it with: mz app install ' + res.out);
    return 0;
  }
  if (sub === 'install') {
    if (!args[1]) { err("mz: 'app install' needs a .pkg file or app directory"); return 1; }
    const res = appman.installApp(args[1], opts);
    out('installed ' + res.meta.label + ' v' + res.meta.version + ' (' + res.meta.id + ')');
    out('  location: ' + res.dest);
    out('  launcher: ready — open with `mz app open ' + res.meta.id + '` or pick it in `mz app home`');
    return 0;
  }
  if (sub === 'list' || sub === 'ls') {
    const rows = appman.listApps(opts);
    if (!rows.length) {
      out('no apps installed — try: mz app new my-app');
      return 0;
    }
    out(pad('ID', 26) + pad('NAME', 18) + pad('VERSION', 10) + pad('WINDOW', 12) + 'PATH');
    for (const r of rows) {
      out(pad(trunc(r.id, 25), 26) + pad(trunc(r.label, 17), 18) + pad(r.version, 10) +
          pad(r.window + '/' + r.kind, 12) + r.path);
    }
    return 0;
  }
  if (sub === 'uninstall' || sub === 'remove') {
    if (!args[1]) { err("mz: 'app uninstall' needs an app id (see mz app list)"); return 1; }
    const removed = appman.uninstallApp(args[1], opts);
    out('removed: ' + removed);
    return 0;
  }
  return null;
}

async function cmdApp(args, opts) {
  const sync = cmdAppSync(args, opts);
  if (sync !== null) return sync;
  const sub = args[0] || 'help';
  if (sub === 'open') {
    if (!args[1]) { err("mz: 'app open' needs an app id or app directory (see mz app list)"); return 1; }
    return await appman.openApp(args[1], { noOpen: !!opts.noOpen });
  }
  if (sub === 'home') {
    return await appman.home({ noPrompt: opts.noPrompt, local: opts.local });
  }
  appUsage();
  return sub === 'help' || sub === '--help' ? 0 : 1;
}

function appUsage() {
  out('usage: mz app <new|check|build|install|list|open|home|uninstall>');
  out('  each command: mz app help   ·  docs: docs/APPS.md in the Mozhi repo');
}

/* Entry point. Returns process exit code. */
async function run(argv) {
  const cmd = argv[0];
  const args = argv.slice(1);
  const opts = {
    local: args.includes('--local'),
    noDeps: args.includes('--no-deps'),
    native: args.includes('--native'),
    dryRun: args.includes('--dry-run'),
    allowDirty: args.includes('--allow-dirty'),
    noPrompt: args.includes('--no-prompt') || !process.stdout.isTTY,
    noOpen: args.includes('--no-open'),
  };
  const rest = args.filter((a) => !['--local', '--no-deps', '--native', '--dry-run', '--allow-dirty', '--no-prompt'].includes(a));

  try {
    switch (cmd) {
      case 'install':
      case 'i':              // short alias (mz i rg = registry manager)
      case 'add':            // legacy alias kept for older docs
        return await cmdInstall(rest, opts);
      case 'uninstall':
      case 'remove':
        return await cmdUninstall(rest, opts);
      case 'rg':             // `mz rg list` short form
        return await rg.runRg(rest, opts);
      case 'list':
      case 'ls':
        return cmdList();
      case 'search':
        return await cmdSearch(rest);
      case 'app':
      case 'apps':
        return await cmdApp(rest, opts);
      case 'pkg':
      case 'package': {
        const sync = cmdPkg(rest, opts);
        if (sync !== null) return sync;
        const sub = rest[0];
        if (sub === 'install') return await cmdInstall(rest.slice(1), opts);
        if (sub === 'search') return await cmdSearch(rest.slice(1));
        if (sub === 'update') return await cmdPkgUpdate(rest.slice(1), opts);
        if (sub === 'remove') return await cmdUninstall(rest.slice(1), opts);
        if (sub === 'publish') return await cmdPkgPublish(rest.slice(1), opts);
        usage();
        return sub === 'help' || sub === '--help' ? 0 : 1;
      }
      case 'help':
      case '--help':
      case '-h':
        usage();
        return 0;
      default:
        usage();
        return 1;
    }
  } catch (e) {
    if (e && (e.rgCode || e.runCode)) {
      err(rg.renderError(e));
    } else {
      err('mz: ' + (e && e.message ? e.message : String(e)));
    }
    return 1;
  }
}

module.exports = { run, usage };
