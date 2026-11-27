'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { execFileSync } = require('node:child_process');
const pkg = require('../npm/lib/pkgman');
const { writeZip, readZip } = require('../npm/lib/zip');
const launcher = path.resolve(__dirname, '../npm/bin/mozhi.js');

function files(binary = 'dist/release/tool', include = true) {
  const map = new Map([
    ['mozhi.toml', Buffer.from('[package]\nname = "tool"\nversion = "1.0.0"\nentry = "src/mod.mz"\nbinary = "' + binary + '"\n')],
    ['src/mod.mz', Buffer.from('fn hello() { return "source" }\n')],
  ]);
  if (include) map.set('dist/release/tool', Buffer.from([0x7f, 0x45, 0x4c, 0x46, 0, 0, 0, 0]));
  return map;
}

test('declared artifact is included unchanged in package ZIP', () => {
  const map = readZip(writeZip(files()));
  const verified = pkg.verifyZip(map, 'tool');
  assert.equal(verified.entry, 'src/mod.mz');
  assert.equal(verified.manifest.binary, 'dist/release/tool');
  assert.deepEqual(map.get('dist/release/tool'), files().get('dist/release/tool'));
});

test('invalid/missing binary paths are rejected before extraction', () => {
  for (const binary of ['../outside', '/absolute', './dist/release/tool', 'src/mod.mz', 'mozhi.toml', 'missing']) {
    assert.throws(() => pkg.verifyZip(files(binary)), undefined, binary);
  }
  assert.throws(() => pkg.verifyZip(files('dist/release/tool', false)), /existing/);
});

test('install restores declared tool permissions but does not execute it', () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'mozhi-binary-pkg-'));
  try {
    // Deliberately non-runnable bytes: installation must not try to run them.
    fs.writeFileSync(path.join(tmp, 'tool.mz.pkg.zip'), writeZip(files()));
    execFileSync(process.execPath, [launcher, 'install', './tool.mz.pkg.zip', '--local'], {
      cwd: tmp, env: { ...process.env, HOME: path.join(tmp, 'home') }, stdio: 'pipe',
    });
    const dest = path.join(tmp, '.mozhi/pkg/tool');
    assert.deepEqual(fs.readFileSync(path.join(dest, 'dist/release/tool')), files().get('dist/release/tool'));
    if (process.platform !== 'win32') {
      assert.equal(fs.statSync(path.join(dest, 'dist/release/tool')).mode & 0o777, 0o755);
      assert.equal(fs.statSync(path.join(dest, 'src/mod.mz')).mode & 0o111, 0);
    }
  } finally { fs.rmSync(tmp, { recursive: true, force: true }); }
});

test('package.toml-only packages can be checked and built too', () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'mozhi-package-toml-'));
  try {
    for (const [name, data] of files()) {
      const file = path.join(tmp, name === 'mozhi.toml' ? 'package.toml' : name);
      fs.mkdirSync(path.dirname(file), { recursive: true }); fs.writeFileSync(file, data);
    }
    const out = path.join(tmp, 'artifact.zip');
    pkg.zipDir(tmp, out);
    assert.ok(readZip(fs.readFileSync(out)).has('tool/dist/release/tool'));
  } finally { fs.rmSync(tmp, { recursive: true, force: true }); }
});
