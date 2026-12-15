'use strict';
/*
 * `mz run <url>` — run a remote Mozhi script (.mz) or MZX module (.mzx)
 * straight from an http(s) URL.
 *
 * The file is streamed to a private temp directory in chunked writes:
 * memory stays constant no matter how large the file is and there is no
 * download size cap — the interpreter's own format checks (e.g. the MZX
 * bounded-format limits) still apply to what it loads. After the
 * interpreter exits, the temp copy is removed.
 *
 * Remote code execution is explicit: `mz run <url>` always prints what it
 * fetched before running it. Local files keep the plain interpreter
 * passthrough (`mozhi run file.mz`) — this module only intercepts URLs.
 *
 * Error codes: RUN1001 usage · RUN1002 interpreter missing ·
 *              RUN2001 network · RUN2002 HTTP status · RUN2003 empty body
 */

const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawnSync } = require('child_process');

const UA = 'mozhi-pkg/3.16 (+https://github.com/crossberry-in/mozhi)';

function fail(code, message, hint) {
  const e = new Error(message);
  e.runCode = code;
  e.runHint = hint;
  return e;
}

function renderError(e) {
  if (e && e.runCode) {
    let s = 'mz: error ' + e.runCode + ': ' + e.message;
    if (e.runHint) s += '\n  hint: ' + e.runHint;
    return s;
  }
  return 'mz: ' + (e && e.message ? e.message : String(e));
}

function interpreterBin() {
  if (process.env.MOZHI_BIN) return process.env.MOZHI_BIN;
  const arch = process.arch === 'x64' ? 'x86_64' : process.arch;
  return path.join(__dirname, '..', 'bin', 'mozhi-' + process.platform + '-' + arch);
}

/* Stream `url` into destPath. Chunked disk writes — constant memory, no
 * size cap. Returns {received, total}. */
async function fetchToFile(url, destPath, { onProgress, timeoutMs = 120000 } = {}) {
  let res;
  try {
    res = await fetch(url, { redirect: 'follow', signal: AbortSignal.timeout(timeoutMs), headers: { 'user-agent': UA } });
  } catch (e) {
    throw fail('RUN2001', 'network error fetching ' + url + ' (' + e.message + ')',
      'check the URL and your connection');
  }
  if (!res.ok) {
    throw fail('RUN2002', 'HTTP ' + res.status + ' for ' + url,
      res.status === 404 ? 'the file does not exist at that URL (check the branch/path)' : undefined);
  }
  if (!res.body) throw fail('RUN2003', 'empty response body for ' + url);

  const total = Number(res.headers.get('content-length') || 0);
  let received = 0;
  let lastNote = 0;
  const ws = fs.createWriteStream(destPath, { mode: 0o600 });
  const reader = res.body.getReader();
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    received += value.length;
    if (!ws.write(value)) await new Promise((resolve) => ws.once('drain', resolve));
    if (onProgress && received - lastNote >= 8 * 1024 * 1024) {
      lastNote = received;
      onProgress(received, total);
    }
  }
  await new Promise((resolve) => ws.end(resolve));
  if (received === 0) throw fail('RUN2003', 'downloaded file is empty: ' + url);
  return { received, total };
}

function fileNameFromUrl(url) {
  const clean = url.split('#')[0].split('?')[0];
  const parts = clean.split('/').filter(Boolean);
  const base = parts.length ? parts[parts.length - 1] : '';
  const safe = base.replace(/[^A-Za-z0-9_.-]/g, '_').slice(-64);
  return safe || 'remote.mz';
}

/* Entry point from bin/mozhi.js for `mz run <url> [args...]`. Returns the
 * process exit code. */
async function run(args) {
  const url = args[0];
  if (!url || !/^https?:\/\//i.test(url)) {
    process.stderr.write('mz: error RUN1001: `mz run` with a URL needs an http(s) address\n');
    process.stderr.write('  usage: mz run "https://example.com/test.mzx" [script args...]\n');
    process.stderr.write('  local files stay on the interpreter passthrough: mz run ./file.mz\n');
    return 1;
  }
  try {
    process.stderr.write('mz run: fetching ' + url + '  (remote code — run only files you trust)\n');
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'mozhi-run-'));
    try {
      const dest = path.join(dir, fileNameFromUrl(url));
      const { received, total } = await fetchToFile(url, dest, {
        onProgress: (rec, tot) => {
          const msg = 'mz run: … ' + (rec / 1048576).toFixed(1) + ' MiB' +
            (tot ? ' / ' + (tot / 1048576).toFixed(1) + ' MiB' : '') + '\n';
          process.stderr.write(msg);
        },
      });
      process.stderr.write('mz run: downloaded ' + (received / 1048576).toFixed(2) + ' MiB' +
        (total ? ' (of ' + (total / 1048576).toFixed(2) + ' MiB)' : '') + ' → running\n');

      const bin = interpreterBin();
      if (!fs.existsSync(bin)) {
        throw fail('RUN1002', 'no Mozhi interpreter available for ' + process.platform + '-' +
          process.arch + (process.env.MOZHI_BIN ? ' (MOZHI_BIN is set but missing: ' + bin + ')' : ''),
          'install @crossberryweb/mozhi (bundled binaries) or set MOZHI_BIN to an interpreter build');
      }
      const child = spawnSync(bin, [dest, ...args.slice(1)], { stdio: 'inherit' });
      if (child.error) throw fail('RUN1002', 'failed to start the interpreter: ' + child.error.message);
      if (child.signal) return 143;
      return child.status === null ? 1 : child.status;
    } finally {
      try { fs.rmSync(dir, { recursive: true, force: true }); } catch { /* best-effort */ }
    }
  } catch (e) {
    process.stderr.write(renderError(e) + '\n');
    return 1;
  }
}

module.exports = { run, fetchToFile, renderError };
