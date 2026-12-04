// Example D — a Node.js application that invokes the Mozhi runtime.
//
// The binding module lives at bindings/nodejs/mozhi.js (koffi FFI over the
// tested C ABI). The npm package is not published; require it by path or
// copy it into your project.
//
// Run from bindings/ (engine built first):
//   MOZHI_ENGINE_LIB=../target/release/libmozhi_engine.so \
//     node examples/nodejs-app/nodejs-app.js tests/fixtures/multiply.mzx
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
