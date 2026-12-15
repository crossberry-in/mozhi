# Node.js Integration

Status: **implemented and tested** (Linux x86_64, Node 24, koffi 3.4).

## 1. What it does

A JavaScript module (`bindings/nodejs/mozhi.js`) exposes the C ABI to
Node.js through koffi, a prebuilt FFI loader — no node-gyp compilation step.
`Runtime.loadFile(...).run()` returns the captured stdout as a string.

The npm package is **not published**; the module is consumed by path or
copied into a project. There is no `@crossberryweb/mozhi` API yet.

## 2. Requirements

- Node.js 18+ (tested on 24)
- `npm install koffi` (prebuilt binaries; no compiler toolchain needed)
- The engine library and a MZX package

## 3. Installation

```sh
cd bindings/nodejs && npm install koffi
export MOZHI_ENGINE_LIB=$REPO/target/release/libmozhi_engine.so
```

Library lookup: `MOZHI_ENGINE_LIB` → `bindings/nodejs/lib/` → system loader.

## 4. Project layout

```
my-app/
├── app.js
├── package.json     # "dependencies": { "koffi": "^3", "mozhi": "file:../bindings/nodejs" }
└── app.mzx
```

## 5. Complete example (Example D)

`bindings/examples/nodejs-app/nodejs-app.js`:

```js
'use strict';

const path = require('node:path');
const {
  Runtime,
  MozhiError,
} = require(path.join(__dirname, '..', '..', 'nodejs', 'mozhi.js'));

async function main() {
  const target = process.argv[2];
  if (!target) {
    console.error(`usage: node ${path.basename(__filename)} app.mzx`);
    process.exitCode = 64;
    return;
  }

  try {
    const runtime = Runtime.loadFile(target);
    try {
      const result = await runtime.run();
      console.log(`Mozhi said: ${result.output}`);
    } finally {
      runtime.close();
    }
  } catch (err) {
    if (err instanceof MozhiError) {
      console.error(`Mozhi error: ${err.message}`);
      process.exitCode = 1;
      return;
    }
    throw err;
  }
}

main().catch((err) => {
  console.error(err);
  process.exitCode = 1;
});
```

## 6. Run and expected output

```sh
MOZHI_ENGINE_LIB=$REPO/target/release/libmozhi_engine.so \
  node bindings/examples/nodejs-app/nodejs-app.js app.mzx
```

```text
Mozhi said: 42
```

## 7. API reference

| Symbol | Signature | Notes |
|---|---|---|
| `Runtime.loadFile(path)` | → `Runtime` | sync, throws `MozhiError` |
| `Runtime.loadBytes(buffer)` | → `Runtime` | 1 GiB cap enforced (3.16.1) |
| `runtime.run()` | → `RunResult` (awaitable) | fresh execution |
| `RunResult.output` | `string` | UTF-8 (lossy) stdout |
| `runtime.close()` | — | required for deterministic teardown |
| `MozhiError` | `Error` subclass | engine diagnostic text |
| `RUNTIME_ABI` | `1` | supported engine ABI |

## 8. Error handling

Invalid and tampered packages throw `MozhiError` with the engine diagnostic
(`MZX001: invalid file size`, `PKG001: package SHA256 mismatch`); the
example prints `Mozhi error: …` and exits 1.

## 9. Troubleshooting

- `koffi.load` fails — check `MOZHI_ENGINE_LIB` points at the built `.so`.
- `engine ABI 2 != supported 1` — rebuild engine and binding together.
- Garbled text — the scalar toolchain emits UTF-8; if you pipe binary data
  use `loadBytes`/raw buffer handling instead of `output`.

## 10. Performance notes

koffi marshals arguments per call; the two-call sizing pattern (size, then
capture) allocates exactly once. Programs run in the native engine — Node is
only the host shell.

## 11. Platforms

Tested on Linux x86_64 with Node 24. koffi ships prebuilds for the usual
desktop/server platforms; anything it supports can load the engine library
(see `COMPATIBILITY_REPORT.md` for the tested matrix).
