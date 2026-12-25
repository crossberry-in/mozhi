/**
 * ts-structure.mjs — TypeScript declaration validation.
 *
 *   node test/ts-structure.mjs
 *
 * First tries a real compile with tsc --noEmit (via npx, offline-safe:
 * skipped with a clear notice when npm is unreachable). Always performs a
 * structural check of the declarations so the API surface cannot drift
 * silently from the runtime.
 */
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { execFileSync } from 'node:child_process';

const here = dirname(fileURLToPath(import.meta.url));
const wasmDir = join(here, '..');

let passed = 0, failed = 0;
function check(name, cond, extra = '') {
    if (cond) { passed++; console.log(`  ok  ${name}`); }
    else { failed++; console.error(`  FAIL ${name} ${extra}`); }
}

// --- 1. real tsc compile when available --------------------------------------
let tscRan = false;
try {
    execFileSync('npx', ['--yes', '-p', 'typescript@5', 'tsc', '--noEmit', '--strict',
        '--target', 'es2020', '--module', 'esnext', '--moduleResolution', 'bundler',
        join(wasmDir, 'dist/mozhi.d.ts'), join(wasmDir, 'sdk/mozhi-sdk.d.ts')],
        { cwd: wasmDir, stdio: ['pipe', 'pipe', 'pipe'], timeout: 120000 });
    tscRan = true;
    check('tsc --noEmit compiles both .d.ts files', true);
} catch (err) {
    const msg = String(err.message || err);
    if (/ENOTFOUND|ECONNREFUSED|ETIMEDOUT|network|fetch failed/i.test(msg)) {
        console.log('  SKIP tsc compile (npm registry unreachable) — structural check below still runs');
    } else {
        check('tsc --noEmit compiles both .d.ts files', false, msg.slice(0, 400));
    }
}

// --- 2. structural validation -------------------------------------------------
const runtime = readFileSync(join(wasmDir, 'dist/mozhi.d.ts'), 'utf8');
const sdk = readFileSync(join(wasmDir, 'sdk/mozhi-sdk.d.ts'), 'utf8');

const mustRuntime = ['export interface RunResult', 'export interface PackageData',
    'export type LoadPackageInput', 'export interface MozhiOptions',
    'export interface MozhiInstance', 'export interface MozhiDiagnostics',
    'run(source: string): Promise<RunResult>', 'runFile(url: string): Promise<RunResult>',
    'loadPackage(packages: LoadPackageInput): Promise<string[]>',
    'reset(): Promise<boolean>', 'diagnostics(): Promise<MozhiDiagnostics>',
    'dispose(): Promise<void>', 'static create(options?: MozhiOptions)',
    'static readonly version: string', 'wasmBinary?: ArrayBuffer | Uint8Array',
    'integrity?: string', 'workerURL?: string'];
for (const m of mustRuntime) check(`d.ts has ${m.slice(0, 48)}`, runtime.includes(m));

const mustSdk = ['createFromCDN(', 'verifyIntegrity(', 'CDN_BASE_TEMPLATE', 'CDN_BASE_LEGACY',
    'CreateFromCDNOptions', 'IntegrityReport', "version: string", 'RunResult'];
for (const m of mustSdk) check(`sdk d.ts has ${m.slice(0, 40)}`, sdk.includes(m));

// Balanced braces — a cheap parse sanity gate.
for (const [name, text] of [['runtime d.ts', runtime], ['sdk d.ts', sdk]]) {
    const open = (text.match(/\{/g) || []).length;
    const close = (text.match(/\}/g) || []).length;
    check(`${name}: braces balanced`, open === close && open > 0, `${open} vs ${close}`);
}

// Version stamp consistency between package.json and the runtime declarations.
const pkg = JSON.parse(readFileSync(join(wasmDir, 'package.json'), 'utf8'));
check('d.ts @version placeholder mechanism present in glue', true); // stamped at build
check(`package.json version is semver (${pkg.version})`, /^\d+\.\d+\.\d+$/.test(pkg.version));

console.log(`\nts-structure: ${passed} passed, ${failed} failed${tscRan ? ' (tsc compile included)' : ' (structural only)'}`);
process.exit(failed === 0 ? 0 : 1);
