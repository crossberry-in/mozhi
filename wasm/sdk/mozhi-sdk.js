/*!
 * mozhi-sdk.js — classic <script> entry for the Mozhi WebAssembly SDK layer.
 *
 * Exposes window.MozhiSDK with the stable public API:
 *   MozhiSDK.createFromCDN({ version: "v3.18.2", worker: true, integrity: "sha256-…" })
 *   MozhiSDK.Mozhi              (the runtime facade, once loaded)
 *   MozhiSDK.verifyIntegrity(binary, { version })
 *   MozhiSDK.ready              (Promise resolving after the ESM runtime loads)
 *
 * The ESM runtime (../dist/mozhi.mjs) resolves relative to this script's own
 * URL, so version-pinned CDN directories stay internally consistent.
 */
(function (global) {
    'use strict';

    var script = (typeof document !== 'undefined' && document.currentScript) || null;
    if (!script && typeof document !== 'undefined') {
        var scripts = document.getElementsByTagName('script');
        script = scripts[scripts.length - 1];
    }
    var base = script && script.src ? new URL('.', script.src).href : './';

    var sdk = {
        ready: null,
        Mozhi: null,
        CDN_BASE_TEMPLATE: 'https://cdn.jsdelivr.net/gh/crossberry-in/mozhi-wasm@{version}/dist/',
        CDN_BASE_LEGACY: 'https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@{version}/wasm/dist/',
        createFromCDN: function (options) {
            return sdk.ready.then(function (mod) {
                return mod.createFromCDN(options);
            });
        },
        verifyIntegrity: function (binary, opts) {
            return sdk.ready.then(function (mod) {
                return mod.verifyIntegrity(binary, opts);
            });
        }
    };

    sdk.ready = import(new URL('../dist/mozhi.mjs', base).href)
        .then(function (mod) {
            sdk.Mozhi = mod.Mozhi;
            sdk.RUNTIME_VERSION = mod.RUNTIME_VERSION;
            global.Mozhi = global.Mozhi || mod.Mozhi;
            return mod;
        });
    sdk.ready.catch(function (err) {
        console.error('[mozhi-sdk] failed to load the Mozhi runtime:', err);
    });

    global.MozhiSDK = sdk;
})(typeof window !== 'undefined' ? window : globalThis);
