/**
 * umd.test.mjs — CommonJS entry (dist/mozhi.js) under Node.js.
 *
 *   node test/umd.test.mjs                # real wasm from dist/
 *   node test/umd.test.mjs --mock        # pure-JS ABI mock
 *
 * Verifies the UMD branch added in 3.19.0: require('…/dist/mozhi.js')
 * exports { MozhiReady, create } and programs execute end-to-end.
 */
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const args = process.argv.slice(2);
const useMock = args.includes('--mock');
const here = dirname(fileURLToPath(import.meta.url));
const wasmDir = join(here, '..');
const require = createRequire(import.meta.url);

let passed = 0, failed = 0;
function check(name, cond, extra = '') {
    if (cond) { passed++; console.log(`  ok  ${name}`); }
    else { failed++; console.error(`  FAIL ${name} ${extra}`); }
}

if (useMock) {
    const { installMock } = await import('./mock-wasm.mjs');
    installMock();
    console.log('umd: [mock] using the pure-JS mozhi_wasm ABI mock');
} else if (!exists(join(wasmDir, 'dist/mozhi.wasm'))) {
    console.error('umd: dist/mozhi.wasm missing — build first (./build.sh)');
    process.exit(1);
}

function exists(p) { try { readFileSync(p); return true; } catch { return false; } }

const entryPath = join(wasmDir, 'dist/mozhi.js');
const api = require(entryPath);

check('CJS export has create()', typeof api.create === 'function');
check('CJS export has MozhiReady promise', api.MozhiReady && typeof api.MozhiReady.then === 'function');

const MozhiClass = await api.MozhiReady;
check('MozhiReady resolves to the class', typeof MozhiClass.create === 'function');
check('Mozhi.version static matches package', /^\d+\.\d+\.\d+/.test(String(MozhiClass.version)), String(MozhiClass.version));

const wasmBinary = useMock ? new Uint8Array(8) : readFileSync(join(wasmDir, 'dist/mozhi.wasm'));
const mz = await api.create({ wasmBinary });
const r = await mz.run('print("CJS works")');
check('run() via CJS entry', r.ok === true && r.stdout.includes('CJS works'), JSON.stringify(r).slice(0, 160));
await mz.dispose();

console.log(`\numd: ${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
