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
    `#!${process.execPath}\nconst fs=require('fs');const args=process.argv.slice(2);const out=args[args.indexOf('-o')+1];const url=args.find(s=>s.startsWith('https://'));if(!url?.startsWith('https://cbmozhi.netlify.app/'))process.exit(7);fs.copyFileSync(process.env.MOZHI_FIXTURES+(url.endsWith('/latest')?'/metadata.json':'/mz'),out);\n`,
  );
  await chmod(join(tools, "curl"), 0o700);
  const home = join(root, "home");
  await mkdir(home);
  // PATH contains only the original installer prerequisites minus jq. The
  // absolute Node shebang above is solely the trusted test transport fixture.
  const source = await readFile(script, "utf8");
  const commands = /for cmd in ([^;]+); do/.exec(source)[1].split(" ");
  assert.ok(
    !commands.some((cmd) =>
      ["jq", "node", "python", "python3", "perl", "ruby", "awk"].includes(cmd),
    ),
  );
  for (const cmd of [...commands, "sh"]) {
    if (cmd === "curl") continue;
    const resolved = spawnSync(
      "/bin/sh",
      ["-c", 'command -v "$1"', "resolve", cmd],
      { encoding: "utf8" },
    );
    assert.equal(resolved.status, 0, cmd);
    await symlink(resolved.stdout.trim(), join(tools, cmd));
  }
  for (const absent of ["jq", "node", "python3", "perl", "ruby", "awk"]) {
    assert.notEqual(
      spawnSync("/bin/sh", ["-c", 'command -v "$1"', "absent", absent], {
        env: { PATH: tools },
      }).status,
      0,
    );
  }
  const env = {
    ...process.env,
    HOME: home,
    PATH: tools,
    MOZHI_FIXTURES: fixtures,
  };
  const run = () =>
    spawnSync("sh", [script], { env, encoding: "utf8", timeout: 60000 });
  let r = run();
  assert.equal(r.status, 0, r.stderr + r.stdout);
  const link = join(home, ".local/bin/mz");
  const raw = await readlink(link);
  let active = await readlink(
    join(home, ".local/share/mozhi-distribution/current"),
  );
  assert.match(
    spawnSync(link, ["--version"], { encoding: "utf8" }).stdout,
    /Mozhi 3.12.0/,
  );
  // Successful managed upgrade/reinstall keeps the old verified generation.
  r = run();
  assert.equal(r.status, 0, r.stderr + r.stdout);
  const storePath = join(home, ".local/share/mozhi-distribution");
  const upgraded = await readlink(join(storePath, "current"));
  assert.notEqual(upgraded, active);
  assert.equal((await stat(join(storePath, active, "mz"))).size, binary.length);
  active = upgraded;
  const receipt = JSON.parse(
    await readFile(join(storePath, active, "receipt.json"), "utf8"),
  );
  assert.equal(receipt.version, "3.12.0");
  assert.equal(receipt.architecture, target);
  assert.equal(receipt.sha256, sha(binary));
  assert.equal(
    receipt.metadata_sha256,
    sha(await readFile(join(storePath, active, "metadata.json"))),
  );
  assert.equal(
    receipt.license_sha256,
    sha(await readFile(join(storePath, active, "LICENSE"))),
  );
  // Full malformed JSON must fail before binary download/activation.
  await writeFile(join(fixtures, "metadata.json"), '{"version":"3.12.0",');
  r = run();
  assert.notEqual(r.status, 0);
  assert.equal(await readlink(join(storePath, "current")), active);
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
  // Malformed journals and receipts must fail closed without removing files.
  await writeFile(
    join(store, ".transaction.json"),
    `{"old":"${active}","old":"","new":"${candidate}","had_bin":1}`,
  );
  r = run();
  assert.notEqual(r.status, 0);
  assert.equal(await readlink(join(store, "current")), active);
  assert.ok((await stat(join(store, ".transaction.json"))).isFile());
  await unlink(join(store, ".transaction.json"));
  const receiptPath = join(store, active, "receipt.json");
  const savedReceipt = await readFile(receiptPath, "utf8");
  await writeFile(
    receiptPath,
    savedReceipt.replace("{", '{"sha256":"' + sha(binary) + '",'),
  );
  metadata.files[target].sha256 = sha(binary);
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  r = run();
  assert.notEqual(r.status, 0);
  assert.equal(await readlink(join(store, "current")), active);
  await writeFile(receiptPath, savedReceipt);
  // Confirm a failed/recovered run did not retain its lock.
  r = run();
  assert.equal(r.status, 0, r.stderr + r.stdout);

  // Version-changing upgrade transaction: explicitly synthetic native ELF
  // 0.0.1 fixture -> unchanged real 3.12.0 archive. No fixture is published.
  const fixtureSource = join(root, "transaction-fixture.c");
  const fixtureBinary = join(root, "transaction-fixture");
  await writeFile(
    fixtureSource,
    '#include <stdio.h>\n#include <string.h>\nint main(int n,char **v){if(n==2&&!strcmp(v[1],"--version")){puts("Mozhi 0.0.1 (transaction test fixture)");return 0;}if(n==3&&!strcmp(v[1],"run")){puts("Mozhi installation verified");return 0;}return 1;}\n',
  );
  const compiled = spawnSync("cc", [fixtureSource, "-o", fixtureBinary], {
    encoding: "utf8",
  });
  assert.equal(compiled.status, 0, compiled.stderr);
  const oldBytes = await readFile(fixtureBinary);
  const upgradeHome = join(root, "upgrade-home");
  await mkdir(upgradeHome);
  env.HOME = upgradeHome;
  metadata.version = "0.0.1";
  Object.assign(metadata.files[target], {
    url: `/0.0.1/${target}.bin`,
    sha256: sha(oldBytes),
    size: oldBytes.length,
  });
  await writeFile(join(fixtures, "mz"), oldBytes);
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  r = run();
  assert.equal(r.status, 0, r.stderr + r.stdout);
  const upgradeStore = join(upgradeHome, ".local/share/mozhi-distribution");
  const oldGeneration = await readlink(join(upgradeStore, "current"));
  metadata.version = "3.12.0";
  Object.assign(metadata.files[target], {
    url: `/3.12.0/${target}.bin`,
    sha256: sha(binary),
    size: binary.length,
  });
  await writeFile(join(fixtures, "mz"), binary);
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  r = run();
  assert.equal(r.status, 0, r.stderr + r.stdout);
  const newGeneration = await readlink(join(upgradeStore, "current"));
  assert.notEqual(newGeneration, oldGeneration);
  assert.ok(newGeneration.startsWith("releases/3.12.0."));
  assert.equal(
    sha(await readFile(join(upgradeStore, oldGeneration, "mz"))),
    sha(oldBytes),
  );
  assert.equal(
    sha(await readFile(join(upgradeStore, newGeneration, "mz"))),
    sha(binary),
  );
});

test("pinned CDN fallback recovers when the distribution API is unavailable", async (t) => {
  if (!process.env.MOZHI_SHELL_TEST_ARCHIVE) {
    t.skip("native hardware job supplies a SHA256-pinned actual archive");
    return;
  }
  const root = await mkdtemp(join(tmpdir(), "mozhi-shell-fallback-"));
  t.after(() => rm(root, { recursive: true, force: true }));
  const target = process.arch === "arm64" ? "linux-aarch64" : "linux-x86_64";
  const archive = resolve(process.env.MOZHI_SHELL_TEST_ARCHIVE);
  const extracted = spawnSync("tar", [
    "-xOf",
    archive,
    `mozhi/${target}/bin/mz`,
  ]);
  assert.equal(extracted.status, 0);
  const binary = extracted.stdout;
  const license = spawnSync("tar", ["-xOf", archive, "mozhi/common/LICENSE"]);
  assert.equal(license.status, 0);
  const fixtures = join(root, "fixtures");
  const tools = join(root, "tools");
  await mkdir(fixtures);
  await mkdir(tools);
  const metadata = {
    version: "3.12.0",
    status: "published",
    license_notices: license.stdout.toString("utf8"),
    files: {
      [target]: {
        filename: `${target}.bin`,
        url: `/3.12.0/${target}.bin`,
        sha256: sha(binary),
        size: binary.length,
      },
    },
    runtime: { smoke_mode: "run", glibc_min: "2.34" },
  };
  await writeFile(join(fixtures, "metadata.json"), JSON.stringify(metadata));
  // Rebuild a pinned runtime archive containing the same verified binary.
  const stage = join(root, "stage");
  await mkdir(join(stage, `mozhi/${target}/bin`), { recursive: true });
  await writeFile(join(stage, `mozhi/${target}/bin/mz`), binary);
  await mkdir(join(stage, "mozhi/common"));
  await writeFile(join(stage, "mozhi/common/LICENSE"), license.stdout);
  const tgz = spawnSync("tar", [
    "-czf",
    join(fixtures, "runtime.tar.gz"),
    "-C",
    stage,
    "mozhi",
  ]);
  assert.equal(tgz.status, 0);
  const url = `https://cbmozhi.netlify.app/`;
  await writeFile(
    join(tools, "curl"),
    `#!${process.execPath}\nconst fs=require('fs');const args=process.argv.slice(2);const out=args[args.indexOf('-o')+1];const u=args.find(s=>s.startsWith('https://'));if(!u?.startsWith('${url}'))process.exit(7);if(u.endsWith('/api/releases/latest'))process.exit(7);if(u.endsWith('.bin'))process.exit(7);if(u.endsWith('/metadata.json')){fs.copyFileSync(process.env.MOZHI_FIXTURES+'/metadata.json',out);process.exit(0);}if(u.endsWith('.tar.gz')){fs.copyFileSync(process.env.MOZHI_FIXTURES+'/runtime.tar.gz',out);process.exit(0);}process.exit(7);\n`,
  );
  await chmod(join(tools, "curl"), 0o700);
  const source = await readFile(script, "utf8");
  const commands = /for cmd in ([^;]+); do/.exec(source)[1].split(" ");
  for (const cmd of [...commands, "sh"]) {
    if (cmd === "curl") continue;
    const resolved = spawnSync(
      "/bin/sh",
      ["-c", 'command -v "$1"', "resolve", cmd],
      { encoding: "utf8" },
    );
    assert.equal(resolved.status, 0, cmd);
    await symlink(resolved.stdout.trim(), join(tools, cmd));
  }
  const home = join(root, "home");
  await mkdir(home);
  const env = {
    ...process.env,
    HOME: home,
    PATH: tools,
    MOZHI_FIXTURES: fixtures,
  };
  const run = () =>
    spawnSync("sh", [script], { env, encoding: "utf8", timeout: 120000 });
  let r = run();
  assert.equal(r.status, 0, r.stderr + r.stdout);
  assert.ok(r.stderr.includes("falling back to the pinned CDN metadata"));
  assert.ok(r.stderr.includes("pinned CDN runtime archive"));
  const storePath = join(home, ".local/share/mozhi-distribution");
  const active = await readlink(join(storePath, "current"));
  const receipt = JSON.parse(
    await readFile(join(storePath, active, "receipt.json"), "utf8"),
  );
  assert.equal(receipt.version, "3.12.0");
  assert.equal(receipt.sha256, sha(binary));
  assert.equal(receipt.architecture, target);
  assert.equal(sha(await readFile(join(storePath, active, "mz"))), sha(binary));
});
