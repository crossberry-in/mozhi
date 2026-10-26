'use strict';
/*
 * Mozhi package manager CLI — `mz install|uninstall|list|search|pkg`.
 *
 * Invoked from bin/mozhi.js before any interpreter passthrough, so these
 * subcommands work for both the `mozhi` and `mz` commands.
 */

const fs = require('fs');
const path = require('path');
const pkgman = require('./pkgman');
const scaffold = require('./scaffold');
const reg = require('./registry');

function out(msg) { process.stdout.write(msg + '\n'); }
function err(msg) { process.stderr.write(msg + '\n'); }

function pad(s, n) {
  s = String(s == null ? '' : s);
  return s.length >= n ? s : s + ' '.repeat(n - s.length);
}

function usage() {
  out('usage:');
  out('  mz install <name>              install a package from the Mozhi registry');
  out('  mz install <name>@<tag>        install a specific release tag');
  out('  mz install @user/repo          install from any Git repo release');
  out('  mz install @user/repo@tag      install a specific repo release tag');
  out('  mz install ./pkg.mz.pkg.zip    install from a local package zip');
  out('  mz install ./pkgdir            install from a local package directory');
  out('  mz uninstall <name>            remove an installed package');
  out('  mz list                        list installed packages');
  out('  mz search [query]              search the package registry');
  out('  mz pkg new <name>              scaffold a new package (with release workflow)');
  out('  mz pkg check [dir]             verify a package directory structure');
  out('  mz pkg zip [dir]               build <name>.mz.pkg.zip from a package dir');
  out('');
  out('options:');
  out('  --local                        install into ./.mozhi/pkg instead of ~/.mozhi/pkg');
  out('');
  out('package layout: package.toml + src/mod.mz; releases carry <name>.mz.pkg.zip');
  out('registry: ' + reg.DEFAULT_REGISTRY_URL);
}

function shortInstallHelp() {
  err("mz: 'install' needs a package argument");
  err('  mz install <name>            # from the Mozhi registry');
  err('  mz install @user/repo        # from any Git repo');
  err('  mz install ./pkg.mz.pkg.zip  # from a local zip');
}

async function cmdInstall(args, opts) {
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
    const dist = p.repo ? p.repo : 'mozhi-doc libs';
    out('  ' + pad(p.name, 20) + pad('v' + (p.version || '?'), 10) + pad(dist, 34));
    if (p.description) out('  ' + pad('', 20) + p.description);
  }
  if (!hits.length) out('  (no matches)');
  return 0;
}

function cmdPkg(args) {
  const sub = args[0] || 'help';
  if (sub === 'new') {
    const name = args[1];
    if (!name) { err("mz: 'pkg new' needs a package name — usage: mz pkg new <name> [dir]"); return 1; }
    const res = scaffold.scaffold(name, args[2]);
    out('created package ' + name + ' in ' + res.root + ' (' + res.files + ' files)');
    out('');
    out('  next steps:');
    out('    cd ' + name);
    out('    mozhi test                  # run the sample test');
    out('    mz pkg check                # verify structure');
    out('    git init && git add -A && git commit -m "initial import"');
    out('    git remote add origin git@github.com:<you>/' + name + '.git && git push -u origin main');
    out('    git tag v0.1.0 && git push origin v0.1.0   # auto-release workflow builds the zip');
    out('');
    out('  others install it with: mz install @<you>/' + name);
    return 0;
  }
  if (sub === 'check') {
    const info = pkgman.checkDir(args[1] || '.');
    out('package structure OK: ' + info.manifest.name +
        (info.manifest.version ? ' v' + info.manifest.version : '') +
        ' — entry: ' + info.manifest.entry + ' (' + info.files + ' files)');
    if (!info.manifest.version) {
      err('mz: warning: package.toml has no version field');
    }
    return 0;
  }
  if (sub === 'zip') {
    const res = pkgman.zipDir(args[1] || '.');
    out('built ' + res.out + ' (' + res.name + (res.version ? ' v' + res.version : '') + ', ' + res.count + ' files)');
    out('attach it to a GitHub release, or let the release workflow do it on tag push.');
    return 0;
  }
  usage();
  return sub === 'help' || sub === '--help' ? 0 : 1;
}

/* Entry point. Returns process exit code. */
async function run(argv) {
  const cmd = argv[0];
  const args = argv.slice(1);
  const opts = { local: args.includes('--local') };
  const rest = args.filter((a) => a !== '--local');

  try {
    switch (cmd) {
      case 'install':
      case 'add':            // legacy alias kept for older docs
        return await cmdInstall(rest, opts);
      case 'uninstall':
      case 'remove':
        return await cmdUninstall(rest, opts);
      case 'list':
      case 'ls':
        return cmdList();
      case 'search':
        return await cmdSearch(rest);
      case 'pkg':
      case 'package':
        return cmdPkg(rest);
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
    err('mz: ' + (e && e.message ? e.message : String(e)));
    return 1;
  }
}

module.exports = { run, usage };
