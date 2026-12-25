/*!
 * mozhi.js — classic <script> / UMD-style entry for the Mozhi WebAssembly SDK.
 *
 * Loads the ESM runtime (mozhi.mjs) that ships in the same directory and
 * exposes `Mozhi` on the page global plus a `mozhi-ready` event. A synchronous
 * loader stub is installed immediately, so `Mozhi.create({...})` works right
 * after the script tag and simply resolves once the real runtime is imported:
 *
 *   <script src="https://cdn.jsdelivr.net/gh/crossberry-in/mozhi-wasm@v3.19.0/dist/mozhi.min.js"></script>
 *   <script>
 *     Mozhi.create({ wasmURL: "…/dist/mozhi.wasm" }).then(mz => mz.run('print("Hello Mozhi!")'));
 *   </script>
 *
 * CommonJS (Node.js ≥ 18) is supported as of 3.19.0:
 *
 *   const Mozhi = require("mozhi-wasm/dist/mozhi.js");   // or ./dist/mozhi.js
 *   Mozhi.MozhiReady.then(() => Mozhi.create({ wasmBinary }).then(mz => …));
 *
 * In CommonJS the module exports `{ MozhiReady, create }` where `MozhiReady`
 * resolves with the real class; `create()` proxies to it exactly like the
 * browser stub. (AMD is not provided: the entry is inherently asynchronous,
 * which AMD's synchronous factory contract cannot express.)
 *
 * All asset paths resolve relative to this file's own location (script src on
 * the web, __dirname in Node), so version-pinned CDN directories stay pinned
 * across mozhi.js / mozhi.mjs / mozhi.wasm.
 */
(function (global) {
    'use strict';

    var isCommonJS = typeof module === 'object' && module != null && !!module.exports;

    // Base directory for mozhi.mjs: the script's own URL on the web,
    // __dirname in Node, './' as a last resort.
    var base = './';
    if (isCommonJS && typeof __dirname === 'string') {
        // new URL() needs a URL as base — convert the fs path to a file:// URL.
        base = require('url').pathToFileURL(__dirname.replace(/\/?$/, '/') + '').href;
    } else if (typeof document !== 'undefined') {
        var script = document.currentScript || null;
        if (!script) {
            // document.currentScript is null inside async loading edges.
            var scripts = document.getElementsByTagName('script');
            script = scripts[scripts.length - 1];
        }
        base = script && script.src ? new URL('.', script.src).href : './';
    }
    var esmURL = new URL('mozhi.mjs', base).href;

    // Resolves with the real Mozhi class once the ESM runtime is imported.
    var MozhiReady = import(esmURL)
        .then(function (mod) {
            global.Mozhi = mod.Mozhi;
            global.MozhiRuntime = mod;
            if (typeof global.CustomEvent === 'function' && typeof global.dispatchEvent === 'function') {
                global.dispatchEvent(new CustomEvent('mozhi-ready', { detail: mod }));
            }
            return mod.Mozhi;
        });

    MozhiReady.catch(function (err) {
        console.error('[mozhi] failed to load the Mozhi WASM runtime from ' + esmURL + ':', err);
    });

    // Synchronous stub so `Mozhi.create(...)` can be called immediately.
    var stub = {
        create: function (options) {
            return MozhiReady.then(function (M) {
                return M.create(options);
            });
        }
    };

    if (isCommonJS) {
        module.exports = { MozhiReady: MozhiReady, create: stub.create };
    } else {
        global.MozhiReady = MozhiReady;
        if (!global.Mozhi) {
            global.Mozhi = stub;
        }
    }
})(typeof window !== 'undefined' ? window : globalThis);
