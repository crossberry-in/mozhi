/**
 * mozhi-sdk.mjs — stable public SDK entry for the Mozhi WebAssembly runtime.
 *
 * Thin, version-aware layer over the canonical runtime in ../dist/mozhi.mjs:
 *   - re-exports everything (Mozhi, RUNTIME_VERSION)
 *   - createFromCDN({ version, ... }): builds a version-pinned jsDelivr URL
 *     (never "latest") and wires mozhi.wasm + mozhi.worker.js to that release
 *   - verifyIntegrity(mz, { version }): fetches SHA256SUMS from the same tag
 *     and re-hashes the delivered mozhi.wasm with crypto.subtle
 *
 * Examples in this package always pin an exact release:
 *   import { Mozhi } from "https://cdn.jsdelivr.net/gh/crossberry-in/mozhi-wasm@v3.19.0/dist/mozhi.mjs";
 */

export { Mozhi, RUNTIME_VERSION, default } from '../dist/mozhi.mjs';

import { Mozhi as _Mozhi } from '../dist/mozhi.mjs';

/**
 * Official jsDelivr GitHub CDN base (version-pinned per release).
 * Primary host: the crossberry-in/mozhi-wasm distribution repo (root layout).
 * The legacy source-mirror path (crossberry-in/mozhi, wasm/ prefix) remains
 * available via CDN_BASE_LEGACY / the cdnBase option — both hosts serve
 * identical release content and both are verified by the release pipeline.
 */
export const CDN_BASE_TEMPLATE = 'https://cdn.jsdelivr.net/gh/crossberry-in/mozhi-wasm@{version}/dist/';

/** Legacy CDN base (source mirror in the mozhi monorepo, wasm/ prefix). */
export const CDN_BASE_LEGACY = 'https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@{version}/wasm/dist/';

/**
 * Create a Mozhi instance pinned to an exact published release.
 * @param {object} options
 * @param {string} options.version           release tag, e.g. "v3.18.2" (required)
 * @param {boolean} [options.worker]         run the VM in a Web Worker
 * @param {string}  [options.integrity]      SRI hash for mozhi.wasm (recommended)
 * @param {string}  [options.cdnBase]        override the CDN base template
 * @param {object}  [options.extra]          forwarded to Mozhi.create()
 */
export async function createFromCDN({ version, worker = false, integrity, cdnBase, ...extra } = {}) {
    if (!version || typeof version !== 'string') {
        throw new TypeError('[mozhi-sdk] createFromCDN: pass an exact release version, e.g. "v3.18.2". Never use "latest".');
    }
    const base = (cdnBase || CDN_BASE_TEMPLATE).replace('{version}', encodeURIComponent(version));
    const instance = await _Mozhi.create({
        wasmURL: base + 'mozhi.wasm',
        worker,
        workerURL: worker ? base + 'mozhi.worker.js' : undefined,
        integrity,
        ...extra,
    });
    instance._cdnBase = base;
    return instance;
}

/**
 * Verify that the mozhi.wasm actually delivered matches SHA256SUMS of the
 * same release tag. Uses Web Crypto (https contexts only).
 * @param {ArrayBuffer|Uint8Array} binary  the bytes you instantiated
 * @param {object} opts  { version } or { sumsURL } to override the manifest URL
 * @returns {Promise<{ok: boolean, expected: string|null, actual: string}>}
 */
export async function verifyIntegrity(binary, { version, sumsURL } = {}) {
    if (!sumsURL && !version) {
        throw new TypeError('[mozhi-sdk] verifyIntegrity: pass { version } or { sumsURL }');
    }
    const url = sumsURL
        || `https://cdn.jsdelivr.net/gh/crossberry-in/mozhi-wasm@${encodeURIComponent(version)}/SHA256SUMS`;
    const res = await fetch(url);
    if (!res.ok) throw new Error(`[mozhi-sdk] SHA256SUMS fetch failed: HTTP ${res.status} (${url})`);
    const text = await res.text();

    let expected = null;
    for (const line of text.split(/\r?\n/)) {
        const m = line.match(/^([0-9a-f]{64})\s+\*?dist\/mozhi\.wasm$/);
        if (m) { expected = m[1]; break; }
    }
    const bytes = binary instanceof Uint8Array ? binary : new Uint8Array(binary);
    const digest = await crypto.subtle.digest('SHA-256', bytes);
    const actual = Array.from(new Uint8Array(digest))
        .map((b) => b.toString(16).padStart(2, '0'))
        .join('');
    return { ok: expected ? expected === actual : false, expected, actual };
}
