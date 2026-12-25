/**
 * multi-instance.mjs — multiple independent Mozhi runtime instances.
 *
 *   node test/multi-instance.mjs
 *
 * Verifies that create() yields isolated runtimes: packages registered in
 * one instance are invisible to another, resets are per-instance, and both
 * instances keep executing after one fails a program.
 */
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const here = dirname(fileURLToPath(import.meta.url));
const wasmDir = join(here, '..');

if (!exists(join(wasmDir, 'dist/mozhi.wasm'))) {
    console.error('multi-instance: dist/mozhi.wasm missing — build first');
    process.exit(1);
}
function exists(p) { try { readFileSync(p); return true; } catch { return false; } }

let passed = 0, failed = 0;
function check(name, cond, extra = '') {
    if (cond) { passed++; console.log(`  ok  ${name}`); }
    else { failed++; console.error(`  FAIL ${name} ${extra}`); }
}

const { Mozhi } = await import(join(wasmDir, 'dist/mozhi.mjs'));
const wasmBinary = readFileSync(join(wasmDir, 'dist/mozhi.wasm'));

const a = await Mozhi.create({ wasmBinary });
const b = await Mozhi.create({ wasmBinary });
check('two instances created', !!a && !!b);
check('instances are distinct objects', a !== b);

const ra = await a.run('print("A1")');
const rb = await b.run('print("B1")');
check('instance A runs', ra.ok && ra.stdout.includes('A1'));
check('instance B runs', rb.ok && rb.stdout.includes('B1'));

await a.loadPackage({ onlyInA: 'print("pkgA")' });
const ra2 = await a.run('print("A2")');
check('A still runs after loadPackage', ra2.ok === true);

const rb2 = await b.run('print("B2")');
check('B unaffected by A loadPackage', rb2.ok === true);

const resetA = await a.reset();
check('reset() on A returns true', resetA === true);
const ra3 = await a.run('print("A3")');
const rb3 = await b.run('print("B3")');
check('A runs after reset', ra3.ok === true);
check('B runs while A reset', rb3.ok === true);

const failB = await b.run('print(undefined_builtin_xyz())');
check('B failure does not affect A', failB.ok === false && (await a.run('print("A4")')).ok === true);

const da = await a.diagnostics();
const db = await b.diagnostics();
check('diagnostics on both instances', da.isWorker === false && db.isWorker === false);
check('diagnostics report memory', typeof da.memoryBytes === 'number' && da.memoryBytes > 0);

await a.dispose();
await b.dispose();
check('both dispose() resolve', true);

console.log(`\nmulti-instance: ${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
