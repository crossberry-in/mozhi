/**
 * mozhi.mjs — canonical runtime for the Mozhi WebAssembly SDK.
 *
 * Exports the `Mozhi` facade (`Mozhi.create({ ... })`) plus `RUNTIME_VERSION`.
 * `dist/mozhi.js` is the classic-<script> shim around this module, and
 * `dist/mozhi.worker.js` is a self-contained worker twin of the ABI layer.
 *
 * Loading strategy:
 *   1. `wasmBinary`  — instantiate directly (self-hosting, tests, no fetch).
 *   2. `wasmURL` / default (mozhi.wasm next to this file) —
 *      `WebAssembly.instantiateStreaming` when the server answers with the
 *      correct `application/wasm` MIME type, transparent `ArrayBuffer`
 *      fallback otherwise (wrong MIME, missing streaming support, odd CORS).
 *
 * The default asset path resolves relative to THIS module URL, so a
 * version-pinned CDN directory keeps every asset pinned to the same release:
 *
 *   https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@v3.19.2/wasm/dist/mozhi.mjs
 *     → automatically pairs with …/wasm/dist/mozhi.wasm and mozhi.worker.js
 */

export const RUNTIME_VERSION = '__MOZHI_WASM_VERSION__';

const DEFAULT_WASM_TIMEOUT_MS = 30000;

function isBrowser() {
    return typeof window !== 'undefined' && typeof document !== 'undefined';
}

function defaultWasmURL() {
    try {
        return new URL('mozhi.wasm', import.meta.url).href;
    } catch (_e) {
        return './mozhi.wasm';
    }
}

function defaultWorkerURL() {
    try {
        return new URL('mozhi.worker.js', import.meta.url).href;
    } catch (_e) {
        return './mozhi.worker.js';
    }
}

/* ------------------------------------------------------------------------ *
 * WebAssembly loading (streaming first, ArrayBuffer fallback)
 * ------------------------------------------------------------------------ */

async function instantiateBytes(bytes) {
    return WebAssembly.instantiate(bytes, {});
}

async function loadWasmModule(opts) {
    if (opts.wasmBinary) {
        const bytes = opts.wasmBinary instanceof Uint8Array
            ? opts.wasmBinary.slice()
            : new Uint8Array(opts.wasmBinary);
        return instantiateBytes(bytes);
    }
    const url = opts.wasmURL || defaultWasmURL();
    const controller = typeof AbortController === 'function' ? new AbortController() : null;
    const timer = controller
        ? setTimeout(() => controller.abort(), opts.timeoutMs || DEFAULT_WASM_TIMEOUT_MS)
        : null;
    let res;
    try {
        res = await fetch(url, {
            integrity: opts.integrity,
            signal: controller ? controller.signal : undefined,
            cache: 'default',
        });
    } catch (err) {
        if (timer) clearTimeout(timer);
        throw new Error(`[mozhi] failed to fetch WASM runtime at ${url}: ${err.message}`);
    }
    if (!res.ok) {
        if (timer) clearTimeout(timer);
        throw new Error(`[mozhi] WASM runtime request failed: HTTP ${res.status} ${res.statusText} (${url})`);
    }
    const contentType = String(res.headers.get('content-type') || '').toLowerCase();
    const streaming =
        contentType.includes('application/wasm') &&
        typeof WebAssembly.instantiateStreaming === 'function';
    if (streaming) {
        try {
            const compiled = await WebAssembly.instantiateStreaming(res, {});
            if (timer) clearTimeout(timer);
            return compiled;
        } catch (_err) {
            // Some hosts lie about the MIME type or taint the body; retry
            // through the ArrayBuffer path below.
        }
    }
    try {
        const bytes = await res.arrayBuffer();
        const compiled = await instantiateBytes(bytes);
        if (timer) clearTimeout(timer);
        return compiled;
    } catch (err) {
        if (timer) clearTimeout(timer);
        throw new Error(
            `[mozhi] could not instantiate mozhi.wasm from ${url}. ` +
            `Content-Type was "${contentType || 'unknown'}" — serve .wasm as application/wasm. ` +
            `Underlying error: ${err.message}`
        );
    }
}

/* ------------------------------------------------------------------------ *
 * Raw ABI wrapper around the mozhi_wasm exports
 * ------------------------------------------------------------------------ */

class WasmVM {
    constructor(instance) {
        this.exports = instance.exports;
        this.memory = this.exports.memory;
        this._decoder = new TextDecoder();
        this._encoder = new TextEncoder();
    }

    /** Fresh view per call — the linear memory may grow between calls. */
    view(ptr, len) {
        return new Uint8Array(this.memory.buffer, ptr, len);
    }

    writeString(text) {
        const bytes = this._encoder.encode(text);
        const ptr = this.exports.mz_alloc(bytes.length);
        if (!ptr) {
            throw new Error('[mozhi] failed to allocate input buffer');
        }
        this.view(ptr, bytes.length).set(bytes);
        return { ptr, len: bytes.length };
    }

    readStaged(getPtr, getLen) {
        const ptr = getPtr();
        const len = getLen();
        if (!ptr || !len) return '';
        return this._decoder.decode(this.view(ptr, len));
    }

    readResultJSON() {
        return this.readStaged(this.exports.mz_result, this.exports.mz_result_len);
    }

    versionString() {
        return this.readStaged(this.exports.mz_version, this.exports.mz_version_len);
    }

    run(source) {
        if (typeof source !== 'string') {
            throw new TypeError('[mozhi] run() expects a source string');
        }
        const input = this.writeString(source);
        let status;
        try {
            status = this.exports.mz_run(input.ptr, input.len);
        } finally {
            if (input.ptr) this.exports.mz_free(input.ptr, input.len);
        }
        const payload = JSON.parse(this.readResultJSON());
        payload.exitCode = status;
        return payload;
    }

    addModule(name, source) {
        const n = this.writeString(name);
        const s = this.writeString(source);
        try {
            return this.exports.mz_add_module(n.ptr, n.len, s.ptr, s.len) === 0;
        } finally {
            this.exports.mz_free(n.ptr, n.len);
            this.exports.mz_free(s.ptr, s.len);
        }
    }

    reset() {
        return this.exports.mz_reset() === 0;
    }
}

/* ------------------------------------------------------------------------ *
 * loadPackage normalization
 * Accepts: "name" is not allowed alone; instead:
 *   { name, source }             one package
 *   [ { name, source }, ... ]    several
 *   { name: source, ... }        map form (names must not collide with
 *                                reserved keys name/source unless single)
 * ------------------------------------------------------------------------ */

function normalizePackages(data) {
    const packages = [];
    if (Array.isArray(data)) {
        for (const item of data) {
            if (item && typeof item.name === 'string' && typeof item.source === 'string') {
                packages.push([item.name, item.source]);
            } else {
                throw new TypeError('[mozhi] loadPackage: array items must be {name, source}');
            }
        }
        return packages;
    }
    if (data && typeof data === 'object') {
        const keys = Object.keys(data);
        if (typeof data.source === 'string' && typeof data.name === 'string' && keys.every((k) => k === 'name' || k === 'source')) {
            packages.push([data.name, data.source]);
            return packages;
        }
        for (const key of keys) {
            const value = data[key];
            if (typeof value !== 'string') {
                throw new TypeError(`[mozhi] loadPackage: map value for "${key}" must be a source string`);
            }
            packages.push([key, value]);
        }
        return packages;
    }
    throw new TypeError('[mozhi] loadPackage: pass {name, source}, [{name, source}…] or {name: source}');
}

/* ------------------------------------------------------------------------ *
 * Worker plumbing (cross-origin CDN friendly)
 * ------------------------------------------------------------------------ */

function spawnWorker(workerURL) {
    // Same-origin worker URL: use directly.
    try {
        return new Worker(workerURL);
    } catch (err) {
        // Cross-origin (CDN) worker URLs throw a SecurityError in most
        // browsers. Boot a same-origin blob shim that importScripts() the
        // CDN script (jsDelivr/unpkg send CORS headers, so this works).
        if (typeof Blob === 'undefined' || typeof URL === 'undefined' || !isBrowser()) {
            throw err;
        }
    }
    const absolute = new URL(workerURL, (typeof document !== 'undefined' && document.baseURI) || self.location.href).href;
    const shim = `importScripts(${JSON.stringify(absolute)});`;
    const blob = new Blob([shim], { type: 'text/javascript' });
    return new Worker(URL.createObjectURL(blob));
}

class MozhiWorkerSession {
    constructor(worker) {
        this.worker = worker;
        this._nextId = 1;
        this._pending = new Map();
        this.worker.onmessage = (event) => this._onMessage(event.data);
        this.worker.onerror = (event) => this._onError(event);
    }

    static create(opts) {
        const worker = spawnWorker(opts.workerURL || defaultWorkerURL());
        return new MozhiWorkerSession(worker);
    }

    _onMessage(data) {
        const pending = data && data.id ? this._pending.get(data.id) : null;
        if (!pending) return;
        this._pending.delete(data.id);
        if (data.ok) pending.resolve(data.result);
        else pending.reject(new Error(`[mozhi worker] ${data.error || 'unknown error'}`));
    }

    _onError(event) {
        const message = `[mozhi worker] ${event.message || 'worker crashed'}`;
        for (const pending of this._pending.values()) pending.reject(new Error(message));
        this._pending.clear();
    }

    call(op, payload) {
        const id = this._nextId++;
        return new Promise((resolve, reject) => {
            this._pending.set(id, { resolve, reject });
            this.worker.postMessage({ id, op, payload });
        });
    }

    init(opts) {
        return this.call('init', {
            wasmURL: opts.wasmURL || null,
            wasmBinary: opts.wasmBinary || null,
            integrity: opts.integrity || null,
        });
    }

    terminate() {
        this.worker.terminate();
        for (const pending of this._pending.values()) {
            pending.reject(new Error('[mozhi worker] disposed'));
        }
        this._pending.clear();
    }
}

/* ------------------------------------------------------------------------ *
 * Public facade
 * ------------------------------------------------------------------------ */

function decorate(result) {
    if (result && typeof result === 'object') {
        result.durationMs = result.durationMs ?? null;
        if (typeof result.value === 'string') {
            // Values travel as JSON-in-JSON; unwrap when parseable.
            try {
                result.value = JSON.parse(result.value);
            } catch (_e) {
                /* keep the raw string */
            }
        }
    }
    return result;
}

export class Mozhi {
    /** SDK release this module was stamped with at build time. */
    static version = RUNTIME_VERSION;

    /**
     * Instantiate the Mozhi WASM runtime.
     * @param {object} [options]
     * @param {string}  [options.wasmURL]     URL of mozhi.wasm (default: next to this module).
     * @param {ArrayBuffer|Uint8Array} [options.wasmBinary] pre-read binary (skips fetch).
     * @param {boolean} [options.worker]      run the VM inside a Web Worker (default false).
     * @param {string}  [options.workerURL]   override mozhi.worker.js location.
     * @param {string}  [options.integrity]   Subresource-Integrity hash for mozhi.wasm.
     * @param {number}  [options.timeoutMs]   fetch timeout (default 30000).
     * @returns {Promise<MozhiInstance>}
     */
    static async create(options = {}) {
        const opts = options || {};
        if (opts.worker) {
            if (typeof Worker !== 'function') {
                throw new TypeError(
                    '[mozhi] worker: true requires a Web Worker host (browser). ' +
                    'This environment has no Worker global — use worker: false (default).'
                );
            }
            const session = MozhiWorkerSession.create(opts);
            const init = await session.init(opts);
            const api = this._apiFromSession(session, init);
            return api;
        }
        const { instance } = await loadWasmModule(opts);
        const vm = new WasmVM(instance);
        return this._apiFromVM(vm);
    }

    static _apiFromVM(vm) {
        return {
            version: vm.versionString(),
            isWorker: false,
            async run(source) {
                const started = now();
                const result = safeRun(vm, source);
                result.durationMs = now() - started;
                return decorate(result);
            },
            async runFile(url) {
                const source = await readSourceText(url);
                const started = now();
                const result = safeRun(vm, source);
                result.durationMs = now() - started;
                return decorate(result);
            },
            async loadPackage(packages) {
                const normalized = normalizePackages(packages);
                const names = [];
                for (const [name, source] of normalized) {
                    if (!vm.addModule(name, source)) {
                        throw new Error(`[mozhi] loadPackage: failed to register "${name}"`);
                    }
                    names.push(name);
                }
                return names;
            },
            async reset() {
                return vm.reset();
            },
            async diagnostics() {
                const memory = vm.exports.memory;
                return {
                    version: vm.versionString(),
                    sdkVersion: RUNTIME_VERSION,
                    isWorker: false,
                    memoryBytes: memory ? memory.buffer.byteLength : null,
                    memoryPages: memory ? memory.buffer.byteLength / 65536 : null,
                    abiExports: ['mz_alloc', 'mz_free', 'mz_run', 'mz_result', 'mz_result_len',
                        'mz_add_module', 'mz_reset', 'mz_version', 'mz_version_len']
                        .filter((name) => typeof vm.exports[name] === 'function'),
                };
            },
            async dispose() {
                /* main-thread VM needs no teardown */
            },
        };
    }

    static _apiFromSession(session, init) {
        const wrap = async (op, started, payload) => {
            const result = await session.call(op, payload);
            if (result && typeof result === 'object' && started != null) {
                result.durationMs = now() - started;
            }
            return decorate(result);
        };
        return {
            version: (init && init.version) || `mozhi-wasm ${RUNTIME_VERSION}`,
            isWorker: true,
            async run(source) {
                const started = now();
                return wrap('run', started, { source });
            },
            async runFile(url) {
                const started = now();
                return wrap('runFile', started, { url });
            },
            async loadPackage(packages) {
                return session.call('loadPackage', { packages });
            },
            async reset() {
                return session.call('reset', {});
            },
            async diagnostics() {
                try {
                    return await session.call('diagnostics', {});
                } catch (_err) {
                    // Older worker build without the diagnostics op.
                    return { version: this.version, sdkVersion: RUNTIME_VERSION, isWorker: true };
                }
            },
            async dispose() {
                session.terminate();
            },
        };
    }
}

function now() {
    return typeof performance !== 'undefined' && performance.now ? performance.now() : Date.now();
}

function isNode() {
    return typeof process !== 'undefined' && !!(process.versions && process.versions.node);
}

/**
 * Read the source for runFile(): http(s)/data URLs go through fetch on every
 * host; bare filesystem paths additionally work in Node.js via node:fs
 * (browsers keep the fetch-only behavior, unchanged).
 */
async function readSourceText(url) {
    const looksRemote = /^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(url);
    if (looksRemote || !isNode()) {
        const res = await fetch(url);
        if (!res.ok) throw new Error(`[mozhi] runFile: HTTP ${res.status} fetching ${url}`);
        return res.text();
    }
    try {
        const fs = await import('node:fs/promises');
        return await fs.readFile(url, 'utf8');
    } catch (err) {
        throw new Error(`[mozhi] runFile: cannot read "${url}" (${err.message})`);
    }
}

/**
 * Execute a program through the raw ABI, converting WASM traps/panics into
 * the same structured result shape as compile/runtime errors, so callers
 * never have to catch exceptions to handle a failed program:
 *   { ok:false, stdout:"", error:"…", value:null, exitCode:-1 }
 */
function safeRun(vm, source) {
    try {
        return vm.run(source);
    } catch (err) {
        const detail = (err && err.message) || String(err);
        return {
            ok: false,
            stdout: '',
            error: `[mozhi] wasm trap: ${detail}`,
            value: null,
            exitCode: -1,
        };
    }
}

export { Mozhi as default };
