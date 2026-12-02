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

test("official upload client sends the original tar.gz, uses archive begin, and never uploads an extracted binary", async (t) => {
  const { mkdtemp, writeFile, rm } = await import("node:fs/promises");
  const { tmpdir } = await import("node:os");
  const { join } = await import("node:path");
  const { inspectArchive } = await import("./release-archive.mjs");
  const file = new URL(
    "../public/install/mozhi-3.12.0-linux-x86_64.tar.gz",
    import.meta.url,
  );
  const bytes = await readFile(file);
  const inspected = inspectArchive(bytes, "linux-x86_64", "3.12.0");
  const tmp = await mkdtemp(join(tmpdir(), "mozhi-client-tar-"));
  t.after(() => rm(tmp, { recursive: true, force: true }));
  await writeFile(join(tmp, "notes"), "Test only");
  await writeFile(join(tmp, "notices"), inspected.notices);
  const result = spawnSync(
    process.execPath,
    [
      "--input-type=module",
      "-e",
      `
 import assert from 'node:assert/strict';import{readFile}from'node:fs/promises';
 const expected=await readFile(${JSON.stringify(file.pathname)});let begins=0,parts=0,completes=0;
 process.argv=[process.execPath,${JSON.stringify(agent.pathname)},'upload','--version','3.12.0','--arch','linux-x86_64','--file',${JSON.stringify(file.pathname)},'--notes',${JSON.stringify(join(tmp, "notes"))},'--notices',${JSON.stringify(join(tmp, "notices"))}];
 globalThis.fetch=async(url,options)=>{
   assert.equal(new Headers(options.headers).has('authorization'),false);
   if(Buffer.isBuffer(options.body)){assert.deepEqual(options.body,expected);parts++;return Response.json({accepted:true});}
   const b=JSON.parse(options.body);
   if(b.operation==='begin_archive'){begins++;assert.equal(b.size,expected.length);return Response.json({upload_id:'fixture',part_size:1048576});}
   assert.equal(b.operation,'complete');completes++;return Response.json({version:'3.12.0',status:'draft'});
 };
 await import(${JSON.stringify(agent.href)});assert.equal(begins,1);assert.equal(parts,1);assert.equal(completes,1);
 `,
    ],
    { encoding: "utf8", timeout: 10000 },
  );
  assert.equal(result.status, 0, result.stderr);
});

test("official client refuses .bin before any API request", async () => {
  const file = new URL("../public/install/linux-x86_64.bin", import.meta.url);
  const result = spawnSync(
    process.execPath,
    [
      "--input-type=module",
      "-e",
      `
 process.argv=[process.execPath,${JSON.stringify(agent.pathname)},'upload','--version','3.12.0','--arch','linux-x86_64','--file',${JSON.stringify(file.pathname)},'--notes','unused','--notices','unused'];
 globalThis.fetch=()=>{throw Error('MUST_NOT_CALL_API');};await import(${JSON.stringify(agent.href)});
 `,
    ],
    { encoding: "utf8", timeout: 5000 },
  );
  assert.notEqual(result.status, 0);
  assert.match(result.stderr, /requires a \.tar\.gz archive/);
  assert.doesNotMatch(result.stderr, /MUST_NOT_CALL_API/);
});
