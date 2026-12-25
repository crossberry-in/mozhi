# Mozhi WASM SDK

`wasm/sdk/` is the stable public API layer over the built runtime in
`wasm/dist/`. The runtime (`dist/mozhi.mjs`) is the only component that talks
to WebAssembly; the SDK adds version pinning and integrity verification.

## Install-free usage (CDN)

```html
<script src="https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@v3.18.2/wasm/sdk/mozhi-sdk.js"></script>
<script>
    MozhiSDK.createFromCDN({
        version: "v3.18.2",   // exact release — "latest" is rejected on purpose
        worker: true,
        // integrity: "sha256-…",  // SRI hash of mozhi.wasm from SHA256SUMS
    }).then(async (mz) => {
        const result = await mz.run('print("Hello Mozhi!")');
        console.log(result.stdout);   // Hello Mozhi!
    });
</script>
```

ES modules:

```js
import { Mozhi, createFromCDN, verifyIntegrity } from
    "https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@v3.18.2/wasm/sdk/mozhi-sdk.mjs";

const mz = await createFromCDN({ version: "v3.18.2", worker: true });
const result = await mz.run(`
    print("Hello from Mozhi WASM!")
`);
console.log(result.stdout);
```

## Public API

| Call | Description |
|---|---|
| `Mozhi.create(options?)` | Raw runtime entry; resolves asset paths relative to `dist/`. |
| `createFromCDN({version, ...})` | SDK entry; builds version-pinned jsDelivr URLs for `mozhi.wasm` and `mozhi.worker.js`. `version` is required and must be an exact tag (e.g. `v3.18.2`); `"latest"` is rejected. |
| `mz.run(source)` | Compile + execute a Mozhi program. Returns `{ok, stdout, error, value, exitCode, durationMs}`. |
| `mz.runFile(url)` | Fetch a `.mz` file, then run it. |
| `mz.loadPackage(data)` | Register virtual packages (`{name, source}` / array / `{name: source}`) so `import x from "name"` resolves and compiles inside the VM. Cross-module function calls are not yet supported by the mozhi-fast VM. |
| `mz.reset()` | Drop all registered packages and captured output. |
| `mz.dispose()` | Terminate the worker (worker mode); no-op otherwise. |
| `mz.version` | e.g. `mozhi-wasm 3.18.2 (mozhi-fast VM)`. |
| `verifyIntegrity(binary, {version})` | Re-hash a `mozhi.wasm` binary and compare against the release `SHA256SUMS`. |

### Options

| Option | Type | Default | Notes |
|---|---|---|---|
| `version` | string | — | Required by `createFromCDN`; exact release tag. |
| `wasmURL` | string | `mozhi.wasm` next to the runtime | Override the binary location. |
| `wasmBinary` | ArrayBuffer \| Uint8Array | — | Pre-read binary; skips fetch (tests, self-hosting). |
| `worker` | boolean | `false` | Run the VM in a Web Worker. |
| `workerURL` | string | `mozhi.worker.js` next to the runtime | Worker location override. |
| `integrity` | string | — | Subresource-Integrity hash for `mozhi.wasm`. |
| `timeoutMs` | number | `30000` | Fetch timeout for the WASM binary. |

## Self-hosting

Copy `dist/` (+ `sdk/` if you use the SDK layer) to any static host:

```
/var/www/mozhi/
├── dist/  (mozhi.wasm, mozhi.js, mozhi.min.js, mozhi.mjs, mozhi.min.mjs,
│            mozhi.d.ts, mozhi.worker.js, mozhi.css)
└── sdk/
```

Requirements on the host:
- `Content-Type: application/wasm` for `.wasm` (else the runtime falls back to
  the slower ArrayBuffer path automatically),
- CORS headers if the page origin differs (`Access-Control-Allow-Origin`),
- no build step, no Node.js, no backend — plain static files.

Then pin your mirror exactly like the CDN examples:

```js
import { Mozhi } from "https://static.example.com/mozhi/dist/mozhi.mjs";
const mz = await Mozhi.create({ wasmURL: "https://static.example.com/mozhi/dist/mozhi.wasm" });
```

## What the browser runtime supports

The WASM build runs the mozhi-fast bytecode VM: variables, arithmetic,
control flow, functions, strings, arrays, JSON builtins, and `print`/`echo`
(output is captured and returned in `result.stdout`). Platform builtins that
need a filesystem, processes, sockets, threads or stdin (`read_file`,
`write_file`, `http_get`, `run`, `sleep`, `input`, `exit`, `now`,
`timestamp`, …) return structured errors in the browser runtime — import
packages with `loadPackage()` instead of relying on the filesystem.
