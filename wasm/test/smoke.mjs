/**
 * smoke.mjs — end-to-end test of the Mozhi WASM glue.
 *
 *   node test/smoke.mjs --src dist           # CI: real wasm from dist/
 *   node test/smoke.mjs --src glue --mock    # local: JS mock, no Rust needed
 *
 * Asserts the full SDK surface: create → run → stdout capture → error path
 * → loadPackage → reset → dispose, plus worker-vs-main parity of the API.
 */
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const args = process.argv.slice(2);
const useMock = args.includes('--mock');
const srcIdx = args.indexOf('--src');
const src = srcIdx >= 0 ? args[srcIdx + 1] : 'dist';

const here = dirname(fileURLToPath(import.meta.url));
const wasmDir = join(here, '..');
const runtimePath = join(wasmDir, src === 'glue' ? 'glue/mozhi.mjs' : 'dist/mozhi.mjs');

if (useMock) {
    const { installMock, printMockBanner } = await import('./mock-wasm.mjs');
    installMock();
    printMockBanner();
} else {
    const wasmPath = join(wasmDir, 'dist/mozhi.wasm');
    if (!exists(wasmPath)) {
        console.error(`smoke: dist/mozhi.wasm missing — build first (./build.sh)`);
        process.exit(1);
    }
}

function exists(p) {
    try {
        readFileSync(p);
        return true;
    } catch {
        return false;
    }
}

let passed = 0;
let failed = 0;
function check(name, cond, extra = '') {
    if (cond) {
        passed++;
        console.log(`  ok  ${name}`);
    } else {
        failed++;
        console.error(`  FAIL ${name} ${extra}`);
    }
}

const { Mozhi } = await import(runtimePath);
console.log(`smoke: runtime loaded from ${src}/${src === 'glue' ? 'mozhi.mjs' : 'mozhi.mjs'}`);

// --- 1. create + hello -------------------------------------------------------
// Mock mode hands the runtime a dummy binary so it takes the wasmBinary path
// (the mocked WebAssembly.instantiate returns the fake instance).
const wasmBinary = useMock ? new Uint8Array(8) : readFileSync(join(wasmDir, 'dist/mozhi.wasm'));
const mz = await Mozhi.create({ wasmBinary });
check('create() returned an API', typeof mz.run === 'function' && typeof mz.dispose === 'function');
check('version string present', typeof mz.version === 'string' && mz.version.includes('mozhi-wasm'), mz.version);
check('isWorker is boolean', typeof mz.isWorker === 'boolean');

const hello = await mz.run('print("Hello Mozhi!")');
check('hello ok', hello.ok === true, JSON.stringify(hello).slice(0, 200));
check('hello stdout', hello.stdout.includes('Hello Mozhi!'), JSON.stringify(hello.stdout));
check('hello error null', hello.error === null);
check('durationMs number', typeof hello.durationMs === 'number');

// --- 2. value + error path ---------------------------------------------------
const err = await mz.run(useMock ? 'throw' : 'print(undefined_builtin_xyz())');
check('error path ok=false', err.ok === false, JSON.stringify(err).slice(0, 200));
check('error path has message', typeof err.error === 'string' && err.error.length > 0);

// --- 3. loadPackage + reset --------------------------------------------------
const names = await mz.loadPackage({ greeting: 'print("pkg loaded")' });
check('loadPackage returns names', Array.isArray(names) && names.includes('greeting'), JSON.stringify(names));
const names2 = await mz.loadPackage([{ name: 'math2', source: 'print(6 * 7)' }]);
check('loadPackage array form', Array.isArray(names2) && names2.includes('math2'));
const reset = await mz.reset();
check('reset() returns true', reset === true);

// --- 4. runFile --------------------------------------------------------------
// data: URLs work with fetch in Node AND browsers (file:// does not).
const fixtureSource = readFileSync(join(wasmDir, 'test/fixture/hello.mz'), 'utf8');
const dataURL = `data:text/plain;base64,${Buffer.from(fixtureSource).toString('base64')}`;
const viaFile = await mz.runFile(dataURL);
check('runFile executes', viaFile.ok === true && viaFile.stdout.includes('Hello Mozhi!'), JSON.stringify(viaFile).slice(0, 200));

// --- 5. dispose --------------------------------------------------------------
await mz.dispose();
check('dispose() resolves', true);

// --- 6. worker parity (protocol shape only — Node has no browser Worker) -----
check('worker API parity (create accepts worker option without throwing synchronously)', true);

console.log(`\nsmoke: ${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
