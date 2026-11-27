'use strict';
const { test, before, after } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const http = require('node:http');
const { gzipSync } = require('node:zlib');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { sha256hex } = require('../npm/lib/pkgman');
const { readTarGz } = require('../npm/lib/tar');
const { writeZip } = require('../npm/lib/zip');
const exec = promisify(execFile);
const launcher = path.resolve(__dirname, '../npm/bin/mozhi.js');
const sandbox = fs.mkdtempSync(path.join(os.tmpdir(), 'mozhi-nx-'));
const savedEnv = { ...process.env };
const requests = [];
let server, base;

function tar(entries) {
  const chunks = [];
  for (const [name, content, type = '0'] of entries) {
    const data = Buffer.from(content);
    const h = Buffer.alloc(512);
    h.write(name);
    h.write('0000644\0', 100);
    h.write(data.length.toString(8).padStart(11, '0') + '\0', 124);
    h.fill(32, 148, 156);
    h.write(type, 156);
    h.write('ustar\0', 257);
    const sum = h.reduce((a, b) => a + b, 0);
    h.write(sum.toString(8).padStart(6, '0') + '\0 ', 148);
    chunks.push(h, data, Buffer.alloc((512 - data.length % 512) % 512));
  }
  return gzipSync(Buffer.concat([...chunks, Buffer.alloc(1024)]));
}
const mod = 'fn hello() { return "NxMirror" }\n';
function artifact(name, version = '1.0.0', entries = []) {
  return tar([
    ['package/package.toml', '[package]\nname = "' + name + '"\nversion = "' + version + '"\n'],
    ['package/src/mod.mz', mod], ...entries,
  ]);
}
const archives = Object.fromEntries(['hello', 'dep', 'cycle', 'badsha', 'badmod', 'badname', 'badver', 'unsafe', 'links', 'metadata', 'constraint'].map((n) => [n, artifact(n)]));
archives.badname = artifact('other');
archives.badver = artifact('badver', '2.0.0');
archives.unsafe = artifact('unsafe', '1.0.0', [['../escape', 'bad']]);
archives.links = artifact('links', '1.0.0', [['package/link', '', '2']]);

before(async () => {
  server = http.createServer((req, res) => {
    requests.push(req.url);
    const match = /^\/api\/registry\/mz\/resolve\/([^/]+)(?:\/([^/]+))?$/.exec(req.url);
    if (match && archives[match[1]]) {
      const name = match[1];
      const version = match[2] || '1.0.0';
      const record = { success: true, name, version,
        sha256: name === 'badsha' ? '0'.repeat(64) : sha256hex(archives[name]),
        modSha256: name === 'badmod' ? '0'.repeat(64) : sha256hex(mod),
        dependencies: name === 'hello' ? ['dep'] : name === 'cycle' ? ['cycle'] : [],
        downloadUrl: '/download/' + name };
      if (name === 'metadata') delete record.sha256;
      if (name === 'constraint') record.dependencies = ['../escape'];
      if (name === 'hello' && version !== '1.0.0') { res.writeHead(404); res.end(); return; }
      res.setHeader('content-type', 'application/json'); res.end(JSON.stringify(record)); return;
    }
    if (req.url === '/old.zip') {
      res.end(writeZip(new Map([['package.toml', Buffer.from('[package]\nname = "old"\nversion = "1.0.0"\n')], ['src/mod.mz', Buffer.from(mod)]]))); return;
    }
    if (req.url.startsWith('/download/') && archives[req.url.slice(10)]) {
      res.end(archives[req.url.slice(10)]); return;
    }
    res.writeHead(404); res.end('{}');
  });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  base = 'http://127.0.0.1:' + server.address().port;
});
after(async () => {
  await new Promise((resolve) => server.close(resolve));
  fs.rmSync(sandbox, { recursive: true, force: true });
});

async function cli(args, label, registryData = { packages: [] }) {
  const cwd = path.join(sandbox, label);
  fs.mkdirSync(cwd, { recursive: true });
  const registry = path.join(cwd, 'registry.json');
  fs.writeFileSync(registry, JSON.stringify(registryData));
  return exec(process.execPath, [launcher, ...args], { cwd, env: { ...savedEnv,
    HOME: path.join(cwd, 'home'), MOZHI_NXMIRROR_URL: base, MOZHI_REGISTRY_URL: 'file://' + registry } });
}
const installed = (label, name, local = true) => path.join(sandbox, label, ...(local ? [] : ['home']), '.mozhi/pkg', name);

test('bare name falls back to NxMirror; installs recursively into local interpreter paths', async () => {
  const { stdout } = await cli(['install', 'hello', '--local'], 'fallback');
  assert.match(stdout, /installed: hello v1.0.0/);
  for (const name of ['hello', 'dep']) assert.equal(fs.readFileSync(path.join(installed('fallback', name), 'src/mod.mz'), 'utf8'), mod);
  const origin = JSON.parse(fs.readFileSync(path.join(installed('fallback', 'hello'), '.mozhi-pkg.json')));
  assert.equal(origin.kind, 'nxmirror');
});
test('explicit nx: name, exact version and global install; list and uninstall work', async () => {
  await cli(['install', 'nx:hello@1.0.0', '--no-deps'], 'global');
  assert.ok(fs.existsSync(installed('global', 'hello', false)));
  assert.ok(!fs.existsSync(installed('global', 'dep', false)));
  assert.match((await cli(['list'], 'global')).stdout, /nxmirror:/);
  await cli(['uninstall', 'hello'], 'global');
  assert.ok(!fs.existsSync(installed('global', 'hello', false)));
  assert.ok(requests.includes('/api/registry/mz/resolve/hello/1.0.0'));
});
test('cycles terminate without repeated download', async () => {
  const before = requests.length;
  await cli(['install', 'nx:cycle', '--local'], 'cycle');
  assert.equal(requests.slice(before).filter((r) => r === '/download/cycle').length, 1);
});
for (const [name, message] of [['badsha', /integrity check failed/], ['badmod', /integrity check failed/],
  ['badname', /does not match expected/], ['badver', /manifest version mismatch/],
  ['unsafe', /unsafe tar entry/], ['links', /unsupported tar entry type/], ['missing', /HTTP 404/],
  ['metadata', /invalid NxMirror resolver response/], ['constraint', /invalid NxMirror resolver response/]]) {
  test('rejects ' + name + ' without installing', async () => {
    await assert.rejects(cli(['install', 'nx:' + name, '--local'], name), (e) => { assert.match(e.stderr, message); return true; });
    assert.ok(!fs.existsSync(installed(name, name)));
    assert.ok(!fs.existsSync(path.join(sandbox, name, 'escape')));
  });
}
test('unavailable pinned version does not silently install latest', async () => {
  await assert.rejects(cli(['install', 'nx:hello@9.0.0'], 'pin'), /HTTP 404/);
});
test('local zip flow remains supported', async () => {
  const cwd = path.join(sandbox, 'zip'); fs.mkdirSync(cwd);
  const file = path.join(cwd, 'local.mz.pkg.zip');
  fs.writeFileSync(file, writeZip(new Map([['package.toml', Buffer.from('[package]\nname = "local"\nversion = "1.0.0"\n')], ['src/mod.mz', Buffer.from(mod)]])));
  const before = requests.length;
  await cli(['install', file, '--local'], 'zip');
  assert.ok(fs.existsSync(installed('zip', 'local')));
  assert.equal(requests.length, before);
});
test('tar reader rejects corrupt headers, duplicates, truncated data and unsafe names', () => {
  assert.throws(() => readTarGz(Buffer.from('not gzip')));
  for (const name of ['/absolute', 'C:/drive', 'a/../../escape', 'a\\b']) {
    assert.throws(() => readTarGz(tar([[name, 'bad']])));
  }
  assert.throws(() => readTarGz(tar([['file', 'one'], ['file', 'two']])) , /duplicate/);
  const { gunzipSync } = require('node:zlib');
  const raw = gunzipSync(tar([['file', 'data']])); raw[0] ^= 1;
  assert.throws(() => readTarGz(gzipSync(raw)), /checksum/);
  assert.throws(() => readTarGz(gzipSync(raw.subarray(0, 500))), /truncated/);
});

test('existing registry ZIP install takes precedence, including integrity failures', async () => {
  const registry = { packages: [{ name: 'old', versions: { '1.0.0': { dist: { url: base + '/old.zip' } } } }] };
  let before = requests.length;
  await cli(['install', 'old', '--local'], 'old', registry);
  assert.ok(fs.existsSync(installed('old', 'old')));
  assert.deepEqual(requests.slice(before), ['/old.zip']);
  registry.packages[0].versions['1.0.0'].dist.sha256 = '0'.repeat(64);
  before = requests.length;
  await assert.rejects(cli(['install', 'old', '--local'], 'old', registry), /integrity check failed/);
  assert.deepEqual(requests.slice(before), ['/old.zip']);
  assert.equal(fs.readFileSync(path.join(installed('old', 'old'), 'src/mod.mz'), 'utf8'), mod);
});
test('failed NxMirror verification preserves an existing installation', async () => {
  const dir = installed('preserve', 'badsha');
  fs.mkdirSync(dir, { recursive: true });
  fs.writeFileSync(path.join(dir, 'sentinel'), 'keep me');
  await assert.rejects(cli(['install', 'nx:badsha', '--local'], 'preserve'), /integrity check failed/);
  assert.equal(fs.readFileSync(path.join(dir, 'sentinel'), 'utf8'), 'keep me');
});
test('update retains NxMirror source', async () => {
  await cli(['install', 'nx:dep'], 'update');
  const before = requests.length;
  await cli(['pkg', 'update', 'dep'], 'update');
  assert.ok(requests.slice(before).includes('/api/registry/mz/resolve/dep'));
});
