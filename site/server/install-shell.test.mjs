import test from "node:test";
import assert from "node:assert/strict";
import {
  readFile,
  mkdtemp,
  mkdir,
  writeFile,
  chmod,
  readlink,
  stat,
  symlink,
  unlink,
  cp,
  rm,
} from "node:fs/promises";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
const sha = (b) => createHash("sha256").update(b).digest("hex");
const script = resolve("public/install.sh");
test("one public shell installer, static safety guards and valid POSIX syntax", async () => {
  const text = await readFile(script, "utf8");
  assert.equal(spawnSync("sh", ["-n", script]).status, 0);
  for (const guard of [
    "sha256sum -c -",
    'verify_runtime "$TEMP/mz"',
    'verify_runtime "$STAGE/mz"',
    "recover_transaction",
    "Existing Mozhi preserved",
    "flock -n 9",
  ])
    assert.ok(text.includes(guard));
  assert.ok(
    text.indexOf('verify_runtime "$TEMP/mz"') <
      text.indexOf('mkdir -p "$BIN_DIR" "$STORE"'),
  );
  assert.ok(
    text.indexOf('verify_runtime "$STAGE/mz"') <
      text.indexOf('atomic_link "$STORE/current" "$NEW"'),
  );
});
test("existing legacy/unrelated active command is preserved before downloads", async (t) => {
  const root = await mkdtemp(join(tmpdir(), "mozhi-preserve-"));
  t.after(() => rm(root, { recursive: true, force: true }));
  const bin = join(root, ".local/bin");
  await mkdir(bin, { recursive: true });
  await symlink("/legacy/mozhi-3.10.0", join(bin, "mz"));
  const r = spawnSync("sh", [script], {
    env: { ...process.env, HOME: root },
    encoding: "utf8",
  });
  if (r.stderr.includes("Required command missing: jq")) {
    t.skip("jq unavailable locally; native CI installs prerequisite");
    return;
  }
  assert.notEqual(r.status, 0);
  assert.equal(await readlink(join(bin, "mz")), "/legacy/mozhi-3.10.0");
  assert.ok(r.stderr.includes("Existing Mozhi preserved"));
});
test("actual immutable native archive: new shell installation and verification failure preserve active link", async (t) => {
  if (!process.env.MOZHI_SHELL_TEST_ARCHIVE) {
    t.skip("native hardware job supplies a SHA256-pinned actual archive");
    return;
  }
  const root = await mkdtemp(join(tmpdir(), "mozhi-shell-native-"));
  t.after(() => rm(root, { recursive: true, force: true }));
  const target = process.arch === "arm64" ? "linux-aarch64" : "linux-x86_64";
  const archive = resolve(process.env.MOZHI_SHELL_TEST_ARCHIVE);
  const pinned = JSON.parse(
    await readFile("../installer/website-release.json", "utf8"),
  ).targets[target];
  assert.equal(sha(await readFile(archive)), pinned.sha256);
  const extracted = spawnSync("tar", [
    "-xOf",
    archive,
    `mozhi/${target}/bin/mz`,
  ]);
  assert.equal(extracted.status, 0);
  const binary = extracted.stdout;
  const fixtures = join(root, "fixtures");
  const tools = join(root, "tools");
  await mkdir(fixtures);
  await mkdir(tools);
  const metadata = {
    version: "3.12.0",
    status: "published",
    license_notices:
      "Native runtime fixture; original notices remain in pinned archive",
    files: {
      [target]: {
        filename: target + ".bin",
        url: `/3.12.0/${target}.bin`,
        sha256: sha(binary),
        size: binary.length,
      },
    },
    runtime: { smoke_mode: "run", glibc_min: "2.34" },
  };
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  await writeFile(join(fixtures, "mz"), binary);
  // Trusted test transport only. The production installer has no URL override
  // or insecure TLS switch; no downloaded code is involved in this fixture.
  await writeFile(
    join(tools, "curl"),
    `#!${process.execPath}\nconst fs=require('fs');const args=process.argv.slice(2);const out=args[args.indexOf('-o')+1];const url=args.find(s=>s.startsWith('https://'));if(!url?.startsWith('https://cbmz.netlify.app/'))process.exit(7);fs.copyFileSync(process.env.MOZHI_FIXTURES+(url.endsWith('/latest')?'/metadata.json':'/mz'),out);\n`,
  );
  await chmod(join(tools, "curl"), 0o700);
  const home = join(root, "home");
  await mkdir(home);
  const env = {
    ...process.env,
    HOME: home,
    PATH: tools + ":" + process.env.PATH,
    MOZHI_FIXTURES: fixtures,
  };
  const run = () =>
    spawnSync("sh", [script], { env, encoding: "utf8", timeout: 60000 });
  let r = run();
  assert.equal(r.status, 0, r.stderr + r.stdout);
  const link = join(home, ".local/bin/mz");
  const raw = await readlink(link);
  const active = await readlink(
    join(home, ".local/share/mozhi-distribution/current"),
  );
  assert.match(
    spawnSync(link, ["--version"], { encoding: "utf8" }).stdout,
    /Mozhi 3.12.0/,
  );
  metadata.files[target].sha256 = "0".repeat(64);
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  r = run();
  assert.notEqual(r.status, 0);
  assert.equal(await readlink(link), raw);
  assert.equal(
    await readlink(join(home, ".local/share/mozhi-distribution/current")),
    active,
  );
  assert.equal((await stat(link)).size, binary.length);
  // Correct SHA/ELF with a wrong exact release version must still fail.
  metadata.version = "3.99.0";
  metadata.files[target].url = `/3.99.0/${target}.bin`;
  metadata.files[target].sha256 = sha(binary);
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  r = run();
  assert.notEqual(r.status, 0);
  assert.ok(r.stderr.includes("Runtime version mismatch"));
  assert.equal(
    await readlink(join(home, ".local/share/mozhi-distribution/current")),
    active,
  );
  // Simulate an interrupted activation with a receipt-verified candidate.
  const store = join(home, ".local/share/mozhi-distribution");
  const candidate = "releases/3.12.0.AbCd1234";
  await cp(join(store, active), join(store, candidate), { recursive: true });
  await writeFile(
    join(store, ".transaction.json"),
    JSON.stringify({ old: active, new: candidate, had_bin: 1 }),
  );
  await unlink(join(store, "current"));
  await symlink(candidate, join(store, "current"));
  // Even a failed subsequent download must first restore the previous link.
  metadata.version = "3.12.0";
  metadata.files[target].url = `/3.12.0/${target}.bin`;
  metadata.files[target].sha256 = "0".repeat(64);
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  r = run();
  assert.notEqual(r.status, 0);
  assert.equal(await readlink(join(store, "current")), active);
  await assert.rejects(stat(join(store, candidate)));
  await assert.rejects(stat(join(store, ".transaction.json")));
});
