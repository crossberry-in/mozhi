/**
 * mock-wasm.mjs — a pure-JS fake of the mozhi_wasm ABI.
 *
 * Purpose: exercise every line of the JS glue (alloc/write/run/read/free,
 * JSON envelope, loadPackage, reset) WITHOUT a real mozhi.wasm binary —
 * usable on machines without a Rust toolchain (`npm run test:glue`).
 * CI uses the real binary instead (`npm test`).
 *
 * The mock implements a tiny interpreter only for the assertions the smoke
 * test makes: `print`/`echo` of string/number literals, and one error case.
 * Everything else returns ok:false with a clear error.
 */

const HELLO = 'Hello Mozhi!';
const ESM_HELLO = 'Hello from Mozhi WASM!';

export function installMock() {
    const memory = new WebAssembly.Memory({ initial: 16, maximum: 512 });
    const allocs = new Map(); // ptr -> {len, cap}
    let bump = 8;
    let resultBytes = new Uint8Array(1024);
    let resultLen = 0;
    const modules = new Map();
    let output = '';

    function alloc(len) {
        if (len === 0) return 0;
        const start = bump;
        bump += len + 1;
        allocs.set(start, { len });
        return start;
    }

    function free(ptr, len) {
        allocs.delete(ptr);
    }

    function writeStringTo(ptr, text) {
        const bytes = new TextEncoder().encode(text);
        new Uint8Array(memory.buffer, ptr, bytes.length).set(bytes);
        return bytes.length;
    }

    function storeResult(text) {
        const bytes = new TextEncoder().encode(text);
        if (bytes.length > resultBytes.length) {
            resultBytes = new Uint8Array(bytes.length);
        }
        resultBytes.set(bytes);
        resultLen = bytes.length;
    }

    function jsonEscape(s) {
        return s.replace(/\\/g, '\\\\').replace(/"/g, '\\"').replace(/\n/g, '\\n');
    }

    function run(ptr, len) {
        const source = new TextDecoder().decode(new Uint8Array(memory.buffer, ptr, len));
        output = '';
        // Micro-interpreter: only literal print/echo statements + error demo.
        const printRe = /^\s*(?:print|echo)\s*\(\s*(["'])(.*?)\1\s*\)\s*;?\s*$/;
        const lines = source.split('\n').map((l) => l.trim()).filter(Boolean);
        let sawHello = false;
        for (const line of lines) {
            const m = line.match(printRe);
            if (m) {
                const text = m[2].replace(/\\n/g, '\n').replace(/\\"/g, '"');
                output += text + '\n';
                if (text === HELLO) sawHello = true;
                continue;
            }
            if (line === 'throw') {
                storeResult(`{"ok":false,"stdout":"${jsonEscape(output)}","error":"mock: deliberate failure"}`);
                return 0;
            }
            if (line.startsWith('print') || line.startsWith('echo')) {
                // Non-literal print — evaluate only 6*7-style integer math.
                const expr = line.replace(/^\s*(?:print|echo)\s*\(/, '').replace(/\)\s*;?\s*$/, '');
                if (/^\s*(\d+\s*[*+\-\/]\s*\d+)\s*$/.test(expr)) {
                    const value = Function(`"use strict"; return (${expr});`)();
                    output += value + '\n';
                    continue;
                }
            }
            storeResult(`{"ok":false,"stdout":"${jsonEscape(output)}","error":"mock runtime: unsupported source (${jsonEscape(line)})"}`);
            return 0;
        }
        void sawHello;
        storeResult(`{"ok":true,"stdout":"${jsonEscape(output)}","error":null,"value":null}`);
        return 0;
    }

    const exportsObj = {
        memory,
        mz_alloc: (len) => alloc(len),
        mz_free: (ptr, len) => free(ptr, len),
        mz_run: (ptr, len) => run(ptr, len),
        mz_result: () => {
            // Copy into fresh memory so detached-buffer rules hold.
            const ptr = alloc(resultLen + 1);
            if (ptr) new Uint8Array(memory.buffer, ptr, resultLen).set(resultBytes.subarray(0, resultLen));
            return ptr;
        },
        mz_result_len: () => resultLen,
        mz_add_module: (np, nl, sp, sl) => {
            const name = new TextDecoder().decode(new Uint8Array(memory.buffer, np, nl));
            const source = new TextDecoder().decode(new Uint8Array(memory.buffer, sp, sl));
            modules.set(name, source);
            return 0;
        },
        mz_reset: () => {
            modules.clear();
            output = '';
            return 0;
        },
        mz_version: () => {
            const text = 'mozhi-wasm 0.0.0-mock (mock VM)';
            const ptr = alloc(text.length + 1);
            if (ptr) writeStringTo(ptr, text);
            return ptr;
        },
        mz_version_len: () => 'mozhi-wasm 0.0.0-mock (mock VM)'.length,
    };

    WebAssembly.instantiate = async () => ({ instance: { exports: exportsObj }, module: {} });
    WebAssembly.instantiateStreaming = async () => ({ instance: { exports: exportsObj }, module: {} });
    WebAssembly.Module = WebAssembly.Module || class Module {};
    WebAssembly.Memory = WebAssembly.Memory || memory.constructor;

    return { HELLO, ESM_HELLO, modules, memory };
}

export function printMockBanner() {
    console.log('[mock] using the pure-JS mozhi_wasm ABI mock (no Rust toolchain needed)');
}
