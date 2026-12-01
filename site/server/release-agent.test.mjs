import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { readFile } from "node:fs/promises";
import test from "node:test";

const agent = new URL("../agent/releases.mjs", import.meta.url);

test("release client works without an API key and sends no Authorization header", () => {
  const env = { ...process.env };
  delete env.mz_API_KEY;
  const result = spawnSync(
    process.execPath,
    [
      "--input-type=module",
      "-e",
      `import assert from 'node:assert/strict';
       process.argv = [process.execPath, ${JSON.stringify(agent.pathname)}, 'inspect', '--version', '3.12.0'];
       globalThis.fetch = async (url, options) => {
         assert.equal(new Headers(options.headers).has('authorization'), false);
         assert.equal(new URL(url).pathname, '/api/releases/3.12.0');
         assert.equal(options.redirect, 'error');
         return Response.json({version:'3.12.0', status:'draft'});
       };
       await import(${JSON.stringify(agent.href)});`,
    ],
    { env, encoding: "utf8", timeout: 5000 },
  );
  assert.equal(result.error, undefined);
  assert.equal(result.status, 0, result.stderr);
  assert.equal(JSON.parse(result.stdout).version, "3.12.0");
});

test("3.12 release command pins the version, not credentials or automatic publication", async () => {
  const pkg = JSON.parse(
    await readFile(new URL("../package.json", import.meta.url), "utf8"),
  );
  assert.equal(
    pkg.scripts["release:3.12"],
    "node agent/releases.mjs --version 3.12.0",
  );
});
