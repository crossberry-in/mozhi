/**
 * cdn-assets.mjs — verify published CDN assets: HTTP 200 + SHA-256 match.
 *
 *   node test/cdn-assets.mjs --version v3.19.0 [--host primary|legacy|both]
 *
 * Checks every distribution file on the version-pinned jsDelivr URLs and
 * compares the delivered bytes against the SHA256SUMS of the same tag.
 * No publishing decision should ever be made without this passing.
 */
const args = process.argv.slice(2);
const version = args[args.indexOf('--version') + 1] || null;
const hostArg = args.includes('--host') ? args[args.indexOf('--host') + 1] : 'both';

if (!version) {
    console.error('cdn-assets: pass --version vX.Y.Z (an exact published tag — never "latest")');
    process.exit(1);
}

const HOSTS = {
    primary: `https://cdn.jsdelivr.net/gh/crossberry-in/mozhi-wasm@${version}`,
    legacy: `https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@${version}/wasm`,
};
const hosts = hostArg === 'both' ? ['primary', 'legacy'] : [hostArg];

const DIST_FILES = ['dist/mozhi.wasm', 'dist/mozhi.js', 'dist/mozhi.min.js', 'dist/mozhi.mjs',
    'dist/mozhi.min.mjs', 'dist/mozhi.d.ts', 'dist/mozhi.worker.js', 'dist/mozhi.css'];
const SDK_FILES = ['sdk/mozhi-sdk.js', 'sdk/mozhi-sdk.mjs', 'sdk/mozhi-sdk.d.ts'];

let passed = 0, failed = 0;
function check(name, cond, extra = '') {
    if (cond) { passed++; console.log(`  ok  ${name}`); }
    else { failed++; console.error(`  FAIL ${name} ${extra}`); }
}

async function sha256hex(bytes) {
    const digest = await crypto.subtle.digest('SHA-256', bytes);
    return Array.from(new Uint8Array(digest)).map((b) => b.toString(16).padStart(2, '0')).join('');
}

// SHA256SUMS lives at the repo root of the distribution repo and inside wasm/
// of the source mirror. Both use paths relative to their own directory.
const SUMS_URL = {
    primary: `${HOSTS.primary}/SHA256SUMS`,
    legacy: `${HOSTS.legacy}/SHA256SUMS`,
};

for (const host of hosts) {
    console.log(`cdn-assets: host=${host} version=${version}`);
    const sumsRes = await fetch(SUMS_URL[host]);
    if (!sumsRes.ok) {
        check(`SHA256SUMS fetch (${host})`, false, `HTTP ${sumsRes.status} ${SUMS_URL[host]}`);
        continue;
    }
    check(`SHA256SUMS fetch (${host}) HTTP 200`, true);
    const sums = await sumsRes.text();
    const expected = new Map();
    for (const line of sums.split(/\r?\n/)) {
        const m = line.match(/^([0-9a-f]{64})\s+\*?(.+)$/);
        if (m) expected.set(m[2], m[1]);
    }
    const files = [...DIST_FILES, ...SDK_FILES];
    for (const f of files) {
        const res = await fetch(`${HOSTS[host]}/${f}`);
        if (res.status !== 200) {
            check(`${f} HTTP 200 (${host})`, false, `HTTP ${res.status}`);
            continue;
        }
        const bytes = new Uint8Array(await res.arrayBuffer());
        const actual = await sha256hex(bytes);
        const want = expected.get(f);
        check(`${f} HTTP 200 + sha256 (${host})`, !!want && actual === want,
            want ? `expected ${want}, got ${actual}` : 'not listed in SHA256SUMS');
    }
    // MIME sanity for the binary on the primary host.
    const wasmRes = await fetch(`${HOSTS[host]}/dist/mozhi.wasm`);
    const mime = String(wasmRes.headers.get('content-type') || '').toLowerCase();
    check(`mozhi.wasm content-type (${host})`, mime.includes('wasm') || mime.includes('octet-stream') || mime.includes('binary'), mime);
}

console.log(`\ncdn-assets: ${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
