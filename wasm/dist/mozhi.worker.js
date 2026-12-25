/*!
 * mozhi.worker.js — classic dedicated-worker twin of the mozhi.wasm ABI.
 *
 * Self-contained on purpose: classic workers cannot use static ES imports, so
 * this file carries its own copy of the WASM loading logic (streaming first,
 * ArrayBuffer fallback) and the raw ABI calls. It is served from the same
 * dist/ directory as mozhi.wasm and, on cross-origin CDNs, is booted through
 * a same-origin blob shim that importScripts() this URL (CORS is required on
 * the CDN — jsDelivr/unpkg send it).
 *
 * Message protocol (mirror of the main-thread facade):
 *   → { id, op: "init",         payload: { wasmURL, wasmBinary, integrity } }
 *   → { id, op: "run",          payload: { source } }
 *   → { id, op: "runFile",      payload: { url } }
 *   → { id, op: "loadPackage",  payload: { packages } }
 *   → { id, op: "reset",        payload: {} }
 *   → { id, op: "diagnostics",  payload: {} }        (added in 3.19.0)
 *   → { id, op: "dispose",      payload: {} }
 *   ← { id, ok: true,  result }  |  { id, ok: false, error }
 */
/* global vm */
'use strict';

var vm = null;

function instantiateBytes(bytes) {
    return WebAssembly.instantiate(bytes, {});
}

async function loadRuntime(payload) {
    if (payload && payload.wasmBinary) {
        return instantiateBytes(payload.wasmBinary);
    }
    var url = (payload && payload.wasmURL) || 'mozhi.wasm';
    var res = await fetch(url, payload && payload.integrity ? { integrity: payload.integrity } : {});
    if (!res.ok) {
        throw new Error('HTTP ' + res.status + ' ' + res.statusText + ' fetching ' + url);
    }
    var contentType = String(res.headers.get('content-type') || '').toLowerCase();
    if (contentType.indexOf('application/wasm') !== -1 && typeof WebAssembly.instantiateStreaming === 'function') {
        try {
            return await WebAssembly.instantiateStreaming(res, {});
        } catch (_err) {
            // Wrong MIME / tainted body — fall through to the ArrayBuffer path.
        }
    }
    return instantiateBytes(await res.arrayBuffer());
}

function view(ptr, len) {
    return new Uint8Array(vm.exports.memory.buffer, ptr, len);
}

function writeString(text) {
    var bytes = new TextEncoder().encode(text);
    var ptr = vm.exports.mz_alloc(bytes.length);
    if (!ptr) throw new Error('failed to allocate input buffer');
    view(ptr, bytes.length).set(bytes);
    return { ptr: ptr, len: bytes.length };
}

function readStaged(getPtr, getLen) {
    var ptr = getPtr();
    var len = getLen();
    if (!ptr || !len) return '';
    return new TextDecoder().decode(view(ptr, len));
}

function runSource(source) {
    if (typeof source !== 'string') throw new TypeError('run() expects a source string');
    var input = writeString(source);
    var status;
    try {
        status = vm.exports.mz_run(input.ptr, input.len);
    } finally {
        if (input.ptr) vm.exports.mz_free(input.ptr, input.len);
    }
    var payload = JSON.parse(readStaged(vm.exports.mz_result, vm.exports.mz_result_len));
    payload.exitCode = status;
    if (payload && typeof payload.value === 'string') {
        try { payload.value = JSON.parse(payload.value); } catch (_e) { /* raw */ }
    }
    return payload;
}

/**
 * Structured trap handling — mirrors the main-thread safeRun(): a WASM trap
 * becomes { ok:false, error:"…", exitCode:-1 } instead of an exception,
 * keeping the result shape uniform for callers.
 */
function safeRunSource(source) {
    try {
        return runSource(source);
    } catch (err) {
        return {
            ok: false,
            stdout: '',
            error: '[mozhi] wasm trap: ' + String((err && err.message) || err),
            value: null,
            exitCode: -1,
        };
    }
}

function loadPackages(packages) {
    var list;
    if (Array.isArray(packages)) {
        list = packages.map(function (item) {
            if (!item || typeof item.name !== 'string' || typeof item.source !== 'string') {
                throw new TypeError('loadPackage: array items must be {name, source}');
            }
            return [item.name, item.source];
        });
    } else if (packages && typeof packages === 'object') {
        var keys = Object.keys(packages);
        if (typeof packages.source === 'string' && typeof packages.name === 'string' &&
            keys.every(function (k) { return k === 'name' || k === 'source'; })) {
            list = [[packages.name, packages.source]];
        } else {
            list = keys.map(function (key) {
                if (typeof packages[key] !== 'string') {
                    throw new TypeError('loadPackage: map value for "' + key + '" must be a source string');
                }
                return [key, packages[key]];
            });
        }
    } else {
        throw new TypeError('loadPackage: pass {name, source}, [{name, source}…] or {name: source}');
    }
    var names = [];
    for (var i = 0; i < list.length; i++) {
        var nameStr = writeString(list[i][0]);
        var srcStr = writeString(list[i][1]);
        try {
            if (vm.exports.mz_add_module(nameStr.ptr, nameStr.len, srcStr.ptr, srcStr.len) !== 0) {
                throw new Error('loadPackage: failed to register "' + list[i][0] + '"');
            }
        } finally {
            vm.exports.mz_free(nameStr.ptr, nameStr.len);
            vm.exports.mz_free(srcStr.ptr, srcStr.len);
        }
        names.push(list[i][0]);
    }
    return names;
}

async function handle(op, payload) {
    payload = payload || {};
    switch (op) {
        case 'init': {
            var compiled = await loadRuntime(payload);
            vm = { exports: compiled.instance.exports };
            if (!vm.exports.mz_run) {
                throw new Error('mozhi.wasm does not export the mozhi ABI (mz_run missing)');
            }
            return { version: readStaged(vm.exports.mz_version, vm.exports.mz_version_len) };
        }
        case 'run':
            return safeRunSource(payload.source);
        case 'runFile': {
            var res = await fetch(payload.url);
            if (!res.ok) throw new Error('runFile: HTTP ' + res.status + ' fetching ' + payload.url);
            return safeRunSource(await res.text());
        }
        case 'loadPackage':
            return loadPackages(payload.packages);
        case 'reset':
            return vm.exports.mz_reset() === 0;
        case 'diagnostics':
            return {
                version: readStaged(vm.exports.mz_version, vm.exports.mz_version_len),
                isWorker: true,
                memoryBytes: vm.exports.memory ? vm.exports.memory.buffer.byteLength : null,
                memoryPages: vm.exports.memory ? vm.exports.memory.buffer.byteLength / 65536 : null,
                abiExports: ['mz_alloc', 'mz_free', 'mz_run', 'mz_result', 'mz_result_len',
                    'mz_add_module', 'mz_reset', 'mz_version', 'mz_version_len']
                    .filter(function (name) { return typeof vm.exports[name] === 'function'; }),
            };
        case 'dispose':
            vm = null;
            return true;
        default:
            throw new Error('unknown op: ' + op);
    }
}

self.onmessage = async function (event) {
    var data = event.data || {};
    try {
        var result = await handle(data.op, data.payload);
        self.postMessage({ id: data.id, ok: true, result: result });
    } catch (err) {
        self.postMessage({ id: data.id, ok: false, error: String((err && err.message) || err) });
    }
};
