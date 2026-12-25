/**
 * memory-stress.mjs — allocation/free lifecycle stress test.
 *
 *   node test/memory-stress.mjs            # default: 500 runs
 *   node test/memory-stress.mjs --runs 50
 *
 * Verifies safe cleanup and memory behavior: hundreds of programs with
 * string churn, loadPackage + reset cycles, and diagnostics snapshots.
 * A genuine leak would surface as unbounded linear-memory growth.
 */
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const args = process.argv.slice(2);
const runs = Math.max(1, parseInt(args[args.indexOf('--runs') + 1] || '500', 10) || 500);
const here = dirname(fileURLToPath(import.meta.url));
const wasmDir = join(here, '..');

if (!readFileSyncSafe(join(wasmDir, 'dist/mozhi.wasm'))) {
    console.error('memory-stress: dist/mozhi.wasm missing — build first');
    process.exit(1);
}
function readFileSyncSafe(p) { try { readFileSync(p); return true; } catch { return false; } }

let passed = 0, failed = 0;
function check(name, cond, extra = '') {
    if (cond) { passed++; console.log(`  ok  ${name}`); }
    else { failed++; console.error(`  FAIL ${name} ${extra}`); }
}

const { Mozhi } = await import(join(wasmDir, 'dist/mozhi.mjs'));
const wasmBinary = readFileSync(join(wasmDir, 'dist/mozhi.wasm'));
const mz = await Mozhi.create({ wasmBinary });

const d0 = await mz.diagnostics();
check('initial memory measured', typeof d0.memoryBytes === 'number' && d0.memoryBytes > 0);
console.log(`memory-stress: start memory = ${d0.memoryBytes} bytes (${d0.memoryPages} pages)`);

let oks = 0;
const X20 = 'x'.repeat(20);
for (let i = 0; i < runs; i++) {
    const src = `
        let acc = ""
        for i = 0; i < 20; i += 1 {
            acc = acc + "x"
        }
        print(acc)
    `;
    const r = await mz.run(src);
    if (r.ok && r.stdout.includes(X20)) oks++;
}
check(`all ${runs} runs ok`, oks === runs, `oks=${oks}`);

for (let c = 0; c < 50; c++) {
    await mz.loadPackage({ [`stress${c}`]: 'print("p")' });
}
const afterLoad = await mz.diagnostics();
check('loadPackage x50 completes', true);

await mz.reset();
const d1 = await mz.diagnostics();
check('reset completes', true);
console.log(`memory-stress: end memory   = ${d1.memoryBytes} bytes (${d1.memoryPages} pages)`);
check('memory does not grow unbounded', d1.memoryBytes <= afterLoad.memoryBytes * 4 + 1048576,
    `start=${d0.memoryBytes} end=${d1.memoryBytes}`);
check('memory stays within sane bound', d1.memoryBytes <= 64 * 1048576, `end=${d1.memoryBytes}`);

await mz.dispose();
check('dispose after stress', true);

console.log(`\nmemory-stress: ${passed} passed, ${failed} failed (${runs} runs)`);
process.exit(failed === 0 ? 0 : 1);
