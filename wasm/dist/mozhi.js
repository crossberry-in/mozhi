/*!
 * mozhi.js — classic <script> entry for the Mozhi WebAssembly SDK.
 *
 * Loads the ESM runtime (mozhi.mjs) that ships in the same directory and
 * exposes `window.Mozhi` plus a `mozhi-ready` event. A synchronous loader
 * stub is installed immediately, so `Mozhi.create({...})` works right after
 * the script tag and simply resolves once the real runtime is imported:
 *
 *   <script src="https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@v3.18.2/wasm/dist/mozhi.min.js"></script>
 *   <script>
 *     Mozhi.create({ wasmURL: "…/mozhi.wasm" }).then(mz => mz.run('print("Hello Mozhi!")'));
 *   </script>
 *
 * All asset paths resolve relative to this script's own URL, so version-pinned
 * CDN directories stay pinned across mozhi.js / mozhi.mjs / mozhi.wasm.
 */
(function (global) {
    'use strict';

    var script = (typeof document !== 'undefined' && document.currentScript) || null;
    if (!script && typeof document !== 'undefined') {
        // document.currentScript is null inside async loading edges.
        var scripts = document.getElementsByTagName('script');
        script = scripts[scripts.length - 1];
    }
    var base = script && script.src ? new URL('.', script.src).href : './';
    var esmURL = new URL('mozhi.mjs', base).href;

    // Resolves with the real Mozhi class once the ESM runtime is imported.
    global.MozhiReady = import(esmURL)
        .then(function (mod) {
            global.Mozhi = mod.Mozhi;
            global.MozhiRuntime = mod;
            if (typeof global.CustomEvent === 'function') {
                global.dispatchEvent(new CustomEvent('mozhi-ready', { detail: mod }));
            }
            return mod.Mozhi;
        });

    global.MozhiReady.catch(function (err) {
        console.error('[mozhi] failed to load the Mozhi WASM runtime from ' + esmURL + ':', err);
    });

    // Synchronous stub so `Mozhi.create(...)` can be called immediately.
    if (!global.Mozhi) {
        global.Mozhi = {
            create: function (options) {
                return global.MozhiReady.then(function (M) {
                    return M.create(options);
                });
            }
        };
    }
})(typeof window !== 'undefined' ? window : globalThis);
