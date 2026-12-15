#!/usr/bin/env node
/*
 * Mozhi interpreter launcher (npm distribution).
 *
 * The official prebuilt interpreter binaries ship inside this package
 * under bin/. This launcher picks the right one for the current
 * platform and hands over the process — arguments, stdio, exit codes
 * and signals all pass through, so `mozhi` behaves exactly like a
 * native binary.
 *
 * npm installs TWO commands from this same launcher:
 *   mozhi  — the canonical command
 *   mz     — the short alias (identical behavior, same binary)
 *
 * Package manager: `mz install|uninstall|list|search|pkg ...` is handled
 * natively by this launcher (lib/) without starting the interpreter —
 * see `mz help pkg`.
 *
 * Bundled official release binaries (v3.10.0 line, static builds with
 * SQLite and the RFC 6234 SHA sources vendored):
 *   bin/mozhi-linux-x86_64
 *   bin/mozhi-linux-arm64
 *
 * Node.js requirement (engines: ">=22"): the launcher only needs
 * child_process, fs, path, zlib and fetch, but the supported Node.js
 * release lines are 22.x, 24.x and 26.x — older lines are end-of-life
 * and print a notice.
 *
 * macOS / Windows / other platforms:
 *   see https://github.com/crossberry-in/mozhi-doc#installation
 */
'use strict';

const { spawn, spawnSync } = require('child_process');
const fs = require('fs');
const path = require('path');

// npm's process.arch uses "x64"; our asset naming uses "x86_64".
const arch = process.arch === 'x64' ? 'x86_64' : process.arch;
const bin = path.join(__dirname, 'mozhi-' + process.platform + '-' + arch);

// Node.js support policy (see engines in package.json): 22.x, 24.x and 26.x
// are the release lines that still receive security updates as of 2026-10.
// End-of-life lines still work — this launcher uses nothing newer than
// child_process/fs/path/zlib/fetch — but users get a one-time notice.
const nodeMajor = parseInt(String(process.version).slice(1), 10);
if (nodeMajor < 22) {
  console.error('[mozhi] Notice: Node.js ' + process.version + ' has reached end of life.');
  console.error('[mozhi] Supported Node.js release lines: 22.x, 24.x, 26.x (https://nodejs.org).');
  console.error('[mozhi] Continuing anyway — the launcher needs nothing newer.');
}

/* ---------------- package manager commands (no interpreter) --------- */

const PKG_COMMANDS = new Set(['install', 'i', 'add', 'rg', 'uninstall', 'remove', 'list', 'ls', 'search', 'pkg', 'package', 'app', 'apps']);

const argv = process.argv.slice(2);

if (argv.length && PKG_COMMANDS.has(argv[0])) {
  const cli = require('../lib/cli.js');
  cli.run(argv).then((code) => process.exit(code === undefined ? 0 : code));
} else if (argv.length && (argv[0] === 'help' || argv[0] === '--help' || argv[0] === '-h')) {
  // Interpreter usage + package manager section appended.
  if (fs.existsSync(bin)) {
    const r = spawnSync(bin, ['--help'], { stdio: ['inherit', 'pipe', 'inherit'] });
    if (r.status === 0 && r.stdout) process.stdout.write(r.stdout);
  }
  const cli = require('../lib/cli.js');
  console.log('\npackage manager (handled by this launcher):');
  cli.usage();
  process.exit(0);
} else if (argv.length && argv[0] === 'run' && /^https?:\/\//i.test(argv[1] || '')) {
  /* `mz run <url>` — stream a remote .mz/.mzx file to a temp copy and run
   * it (any size, constant memory). Local files keep the interpreter
   * passthrough below. */
  const runurl = require('../lib/runurl.js');
  runurl.run(argv.slice(1)).then((code) => process.exit(code === undefined ? 0 : code));
} else {
  /* ---------------- interpreter passthrough ------------------------- */

  // MOZHI_BIN wins (same rule as `mz pkg test`), then the bundled copy.
  const effectiveBin = process.env.MOZHI_BIN || bin;
  if (!fs.existsSync(effectiveBin)) {
    console.error('[mozhi] No bundled interpreter for ' + process.platform + '-' + process.arch +
      (process.env.MOZHI_BIN ? ' (MOZHI_BIN is set but missing: ' + effectiveBin + ')' : '') + '.');
    console.error('[mozhi] This package ships official v3.10.0 binaries for:');
    console.error('[mozhi]   linux-x86_64, linux-arm64 (fully static — works on glibc, Alpine, Termux)');
    console.error('[mozhi] For macOS, Windows and other platforms use the installer:');
    console.error('[mozhi]   curl -fsSL https://github.com/crossberry-in/mozhi-doc/raw/main/install.sh | bash');
    process.exit(1);
  }

  const child = spawn(effectiveBin, argv, { stdio: 'inherit' });

  child.on('error', (err) => {
    console.error('[mozhi] Failed to start interpreter: ' + err.message);
    process.exit(1);
  });

  child.on('exit', (code, signal) => {
    if (signal) {
      // propagate fatal signals (SIGINT/SIGTERM...) with the correct exit status
      process.kill(process.pid, signal);
    } else {
      process.exit(code === null ? 0 : code);
    }
  });
}
