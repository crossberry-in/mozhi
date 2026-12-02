import { gunzipSync, gzipSync } from "node:zlib";
import test, { after } from "node:test";
import assert from "node:assert/strict";
import { readFile, writeFile, mkdtemp, rm, mkdir } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { execFileSync } from "node:child_process";
import * as pgp from "openpgp";
import { buildDeb } from "../agent/apt-build.mjs";
import { inspectArchive } from "./release-archive.mjs";
import {
  inspectDeb,
  sha256,
  indexesFor,
  readTarGz,
  validateRuntimeDependencies,
} from "./apt-format.mjs";
import { signSnapshot, verifySnapshot } from "./apt-signatures.mjs";
import { fixture } from "./fixtures/sdk-http.mjs";
const passphrase = "TEST ONLY ephemeral key passphrase";
const keypair = await pgp.generateKey({
  type: "rsa",
  rsaBits: 2048,
  userIDs: [{ name: "ISOLATED TEST KEY NOT OFFICIAL" }],
  passphrase,
  format: "armored",
});
const fingerprint = (
  await pgp.readKey({ armoredKey: keypair.publicKey })
).getFingerprint();
const env = {
  NXMIRROR_APP_DB_ID: "nxdb-test-only",
  NXMIRROR_APP_DB_PASSWORD: "fixture-db-password",
  MOZHI_APT_ADMIN_TOKEN: "T".repeat(43),
  MOZHI_APT_PUBLIC_KEY_B64: Buffer.from(keypair.publicKey).toString("base64"),
  MOZHI_APT_FINGERPRINT: fingerprint,
};
const headers = { authorization: `Bearer ${env.MOZHI_APT_ADMIN_TOKEN}` };
const work = await mkdtemp(join(tmpdir(), "mozhi-apt-unit-"));
const packages = [],
  bytesByArch = {},
  identities = {};
let notices;
// Synthetic stable *source metadata* exists only in this isolated fixture.
// Executables are the unchanged real experimental 3.12.0 native bytes. These
// test packages/keys are never published as an official stable release.
for (const [arch, native] of [
  ["amd64", "linux-x86_64"],
  ["arm64", "linux-aarch64"],
]) {
  const archive = new URL(
    `../public/install/mozhi-3.12.0-${native}.tar.gz`,
    import.meta.url,
  );
  const bytes = await readFile(archive);
  const inspected = inspectArchive(bytes, native, "3.12.0");
  notices = inspected.notices;
  identities[native] = inspected.executable;
  const output = join(work, `mozhi_3.12.0_${arch}.deb`);
  packages.push(
    await buildDeb({
      archive: archive.pathname,
      output,
      version: "3.12.0",
      arch,
      archiveSha256: sha256(bytes),
      archiveSize: bytes.length,
      channel: "stable",
    }),
  );
  bytesByArch[arch] = await readFile(output);
}
const signed = await signSnapshot({
  packages,
  architectures: ["amd64", "arm64"],
  privateKey: keypair.privateKey,
  passphrase,
  publicKey: keypair.publicKey,
  fingerprint,
});
const payload = {
  architectures: ["amd64", "arm64"],
  packages,
  files: Object.fromEntries(
    Object.entries(signed).map(([p, b]) => [p, b.toString("base64")]),
  ),
};
after(() => rm(work, { recursive: true, force: true }));
async function setup(t, options = {}) {
  const f = await fixture(t, env, options);
  assert.equal((await f.request("/api/health")).status, 200);
  const catalog = {
    latest: "3.12.0",
    audit: [],
    releases: {
      "3.12.0": {
        version: "3.12.0",
        status: "published",
        channel: "stable",
        smoke_mode: "run",
        glibc_min: "2.34",
        notices,
        files: Object.fromEntries(
          Object.entries(identities).map(([a, x]) => [
            a,
            { sha256: x.sha256, size: x.size },
          ]),
        ),
      },
    },
  };
  f.sql
    .prepare("UPDATE mozhi_distribution_catalog SET data=? WHERE id=1")
    .run(JSON.stringify(catalog));
  return f;
}
async function upload(f, arch) {
  const bytes = bytesByArch[arch];
  let r = await f.request(
    "/api/apt/uploads",
    "POST",
    {
      version: "3.12.0",
      architecture: arch,
      size: bytes.length,
      sha256: sha256(bytes),
    },
    headers,
  );
  assert.equal(r.status, 201, await r.clone().text());
  const u = await r.json();
  for (let part = 0; part < u.part_count; part++) {
    r = await f.request(
      `/api/apt/uploads/${u.upload_id}/parts/${part}`,
      "PUT",
      bytes.subarray(part * u.part_size, (part + 1) * u.part_size),
      headers,
    );
    assert.equal(r.status, 200, await r.clone().text());
  }
  r = await f.request(
    `/api/apt/uploads/${u.upload_id}/complete`,
    "POST",
    {},
    headers,
  );
  assert.equal(r.status, 200, await r.clone().text());
  return r.json();
}

test("real Debian packages contain exact original ELF bytes, both commands and complete legal notices", () => {
  for (const p of packages) {
    const d = inspectDeb(bytesByArch[p.architecture], {
      version: p.version,
      arch: p.architecture,
      binary_sha256: p.binary_sha256,
      binary_size:
        identities[
          p.architecture === "amd64" ? "linux-x86_64" : "linux-aarch64"
        ].size,
      notices,
      channel: "stable",
    });
    assert.equal(d.sha256, p.sha256);
    assert.equal(
      execFileSync(
        "dpkg-deb",
        ["-f", join(work, p.filename.split("/").at(-1)), "Architecture"],
        { encoding: "utf8" },
      ).trim(),
      p.architecture,
    );
    const corrupt = Buffer.from(bytesByArch[p.architecture]);
    corrupt[0] ^= 1;
    assert.throws(() => inspectDeb(corrupt, {}));
  }
});
test("encrypted ephemeral keys produce real SHA256 signatures accepted by gpgv; tampered/expired/mismatched snapshots fail", async () => {
  const verified = await verifySnapshot({
    files: signed,
    packages,
    architectures: ["amd64", "arm64"],
    publicKey: keypair.publicKey,
    fingerprint,
  });
  assert.equal(verified.id, sha256(signed.Release));
  const dir = join(work, "gpg");
  await mkdir(dir);
  await writeFile(
    join(dir, "key.gpg"),
    (await pgp.readKey({ armoredKey: keypair.publicKey })).write(),
  );
  await writeFile(join(dir, "InRelease"), signed.InRelease);
  await writeFile(join(dir, "Release"), signed.Release);
  await writeFile(join(dir, "Release.gpg"), signed["Release.gpg"]);
  execFileSync(
    "gpgv",
    [
      "--homedir",
      dir,
      "--keyring",
      join(dir, "key.gpg"),
      join(dir, "InRelease"),
    ],
    { stdio: "pipe" },
  );
  execFileSync(
    "gpgv",
    [
      "--homedir",
      dir,
      "--keyring",
      join(dir, "key.gpg"),
      join(dir, "Release.gpg"),
      join(dir, "Release"),
    ],
    { stdio: "pipe" },
  );
  await assert.rejects(
    verifySnapshot({
      files: {
        ...signed,
        Release: Buffer.from(
          signed.Release.toString().replace("Origin: Mozhi", "Origin: Other"),
        ),
      },
      packages,
      architectures: ["amd64", "arm64"],
      publicKey: keypair.publicKey,
      fingerprint,
    }),
  );
  await assert.rejects(
    verifySnapshot({
      files: signed,
      packages,
      architectures: ["amd64", "arm64"],
      publicKey: keypair.publicKey,
      fingerprint: "0".repeat(40),
    }),
  );
  await assert.rejects(
    verifySnapshot({
      files: signed,
      packages,
      architectures: ["amd64", "arm64"],
      publicKey: keypair.publicKey,
      fingerprint,
      now: Date.now() + 8 * 86400000,
    }),
  );
  assert.throws(() =>
    indexesFor(
      packages.filter((p) => p.architecture === "amd64"),
      ["amd64", "arm64"],
    ),
  );
});
test("APT admin auth fails before SDK access, public endpoints reject writes, legacy APIs stay keyless", async (t) => {
  const f = await fixture(t, env);
  assert.equal((await f.request("/api/apt/uploads", "POST", {})).status, 401);
  assert.equal(f.connectOptions.length, 0);
  assert.equal((await f.request("/apt/key.gpg", "POST", {})).status, 405);
  assert.equal(f.connectOptions.length, 0);
  assert.equal((await f.request("/api/health")).status, 200);
  assert.equal((await f.request("/api/releases")).status, 200);
  assert.equal((await f.request("/api/apt/status")).status, 404);
  const key = await f.request("/apt/key.gpg");
  assert.equal(key.status, 200);
  assert.match(await key.text(), /BEGIN PGP PUBLIC KEY BLOCK/);
});
test("experimental source releases cannot enter the official stable APT channel", async (t) => {
  const f = await setup(t);
  const c = JSON.parse(
    f.sql.prepare("SELECT data FROM mozhi_distribution_catalog").get().data,
  );
  c.releases["3.12.0"].channel = "experimental";
  f.sql
    .prepare("UPDATE mozhi_distribution_catalog SET data=?")
    .run(JSON.stringify(c));
  assert.equal(
    (
      await f.request(
        "/api/apt/uploads",
        "POST",
        {
          version: "3.12.0",
          architecture: "amd64",
          size: packages[0].size,
          sha256: packages[0].sha256,
        },
        headers,
      )
    ).status,
    409,
  );
});
test("actual SDK: private Debian uploads, verified signed atomic snapshot, read-only pool/by-hash, conflicts and rollback", async (t) => {
  const f = await setup(t);
  for (const arch of ["amd64", "arm64"]) await upload(f, arch);
  assert.equal((await f.request("/apt/" + packages[0].filename)).status, 404);
  const invalid = structuredClone(payload);
  invalid.files.Release = Buffer.from("unsigned").toString("base64");
  assert.equal(
    (
      await f.request(
        "/api/apt/publish",
        "POST",
        { ...invalid, expected_revision: 0 },
        headers,
      )
    ).status,
    422,
  );
  let r = await f.request(
    "/api/apt/publish",
    "POST",
    { ...payload, expected_revision: 0 },
    headers,
  );
  assert.equal(r.status, 200, await r.clone().text());
  const activation = await r.json();
  assert.equal(
    (
      await f.request(
        "/api/apt/publish",
        "POST",
        { ...payload, expected_revision: 0 },
        headers,
      )
    ).status,
    409,
  );
  const status = await (await f.request("/api/apt/status")).json();
  assert.equal(status.available, true);
  assert.deepEqual(status.architectures, ["amd64", "arm64"]);
  for (const p of packages) {
    const download = await f.request("/apt/" + p.filename);
    assert.equal(download.status, 200);
    assert.equal(sha256(Buffer.from(await download.arrayBuffer())), p.sha256);
  }
  const index = "main/binary-amd64/Packages.gz";
  r = await f.request(
    `/apt/dists/stable/main/binary-amd64/by-hash/SHA256/${sha256(signed[index])}`,
  );
  assert.equal(r.status, 200);
  assert.deepEqual(Buffer.from(await r.arrayBuffer()), signed[index]);
  assert.equal(
    (await f.request("/apt/dists/stable/main/binary-i386/Packages")).status,
    404,
  );
  assert.equal((await f.request("/apt/pool/main/missing.deb")).status, 404);
  assert.equal(
    (
      await f.request(
        "/api/apt/rollback",
        "POST",
        { snapshot: activation.snapshot, expected_revision: 1 },
        headers,
      )
    ).status,
    200,
  );
  assert.equal(
    (
      await f.request(
        "/api/apt/rollback",
        "POST",
        { snapshot: activation.snapshot, expected_revision: 1 },
        headers,
      )
    ).status,
    409,
  );
});

test("APT upload/publish remains blocked by genuine unsafe CAS and missing trust configuration", async (t) => {
  const missing = await fixture(t, {
    NXMIRROR_APP_DB_ID: "nxdb-test-only",
    NXMIRROR_APP_DB_PASSWORD: "fixture-db-password",
  });
  assert.equal((await missing.request("/apt/key.gpg")).status, 503);
  assert.equal(
    (await missing.request("/api/apt/uploads", "POST", {}, headers)).status,
    503,
  );
  assert.equal(missing.connectOptions.length, 0);
  const f = await fixture(t, env, { faults: { unsafeCAS: true } });
  assert.equal(
    (
      await f.request(
        "/api/apt/uploads",
        "POST",
        {
          version: "3.12.0",
          architecture: "amd64",
          size: packages[0].size,
          sha256: packages[0].sha256,
        },
        headers,
      )
    ).status,
    503,
  );
  assert.equal(
    f.sql.prepare("SELECT count(*) AS n FROM mozhi_apt_uploads").get().n,
    0,
  );
});

test("APT advertises only explicitly complete signed architectures; old pool and by-hash objects survive snapshot changes", async (t) => {
  const f = await setup(t);
  for (const a of ["amd64", "arm64"]) await upload(f, a);
  const first = await f.request(
    "/api/apt/publish",
    "POST",
    { ...payload, expected_revision: 0 },
    headers,
  );
  assert.equal(first.status, 200);
  const firstId = (await first.json()).snapshot;
  const subset = packages.filter((p) => p.architecture === "arm64");
  const newer = await signSnapshot({
    packages: subset,
    architectures: ["arm64"],
    privateKey: keypair.privateKey,
    passphrase,
    publicKey: keypair.publicKey,
    fingerprint,
  });
  const b = {
    architectures: ["arm64"],
    packages: subset,
    files: Object.fromEntries(
      Object.entries(newer).map(([p, v]) => [p, v.toString("base64")]),
    ),
    expected_revision: 1,
  };
  assert.equal(
    (await f.request("/api/apt/publish", "POST", b, headers)).status,
    200,
  );
  assert.deepEqual(
    (await (await f.request("/api/apt/status")).json()).architectures,
    ["arm64"],
  );
  assert.equal(
    (await f.request("/apt/dists/stable/main/binary-amd64/Packages")).status,
    404,
  );
  assert.equal((await f.request("/apt/" + packages[0].filename)).status, 200);
  assert.equal(
    (
      await f.request(
        "/apt/dists/stable/main/binary-amd64/by-hash/SHA256/" +
          sha256(signed["main/binary-amd64/Packages"]),
      )
    ).status,
    200,
  );
  assert.equal(
    (
      await f.request(
        "/api/apt/rollback",
        "POST",
        { snapshot: firstId, expected_revision: 2 },
        headers,
      )
    ).status,
    200,
  );
  assert.deepEqual(
    (await (await f.request("/api/apt/status")).json()).architectures,
    ["amd64", "arm64"],
  );
});

test("two independent authenticated publications against the same revision have exactly one durable winner", async (t) => {
  const f = await setup(t);
  for (const a of ["amd64", "arm64"]) await upload(f, a);
  const candidates = [];
  for (const arch of ["amd64", "arm64"]) {
    const subset = packages.filter((p) => p.architecture === arch);
    const files = await signSnapshot({
      packages: subset,
      architectures: [arch],
      privateKey: keypair.privateKey,
      passphrase,
      publicKey: keypair.publicKey,
      fingerprint,
    });
    candidates.push({
      architectures: [arch],
      packages: subset,
      files: Object.fromEntries(
        Object.entries(files).map(([p, b]) => [p, b.toString("base64")]),
      ),
      expected_revision: 0,
    });
  }
  const responses = await Promise.all(
    candidates.map((p) => f.request("/api/apt/publish", "POST", p, headers)),
  );
  assert.deepEqual(responses.map((r) => r.status).sort(), [200, 409]);
  const state = f.sql
    .prepare("SELECT revision,history FROM mozhi_apt_state")
    .get();
  assert.equal(state.revision, 1);
  assert.equal(JSON.parse(state.history).length, 1);
});

test("Debian payload reader rejects path traversal, absolute paths, links, duplicates and privileged modes", () => {
  const deb = bytesByArch.amd64;
  let data;
  for (let offset = 8; offset < deb.length;) {
    const h = deb.subarray(offset, offset + 60);
    const name = h.subarray(0, 16).toString().trim().replace(/\/$/, "");
    const size = Number(h.subarray(48, 58).toString().trim());
    if (name === "data.tar.gz")
      data = deb.subarray(offset + 60, offset + 60 + size);
    offset += 60 + size + (size % 2);
  }
  const tar = gunzipSync(data);
  function mutate(edit) {
    const b = Buffer.from(tar);
    edit(b);
    b.fill(32, 148, 156);
    let sum = 0;
    for (let i = 0; i < 512; i++) sum += b[i];
    b.write(sum.toString(8).padStart(6, "0") + "\0 ", 148, "ascii");
    return gzipSync(b);
  }
  for (const bad of [
    mutate((b) => {
      b.fill(0, 0, 100);
      b.write("../outside", 0);
    }),
    mutate((b) => {
      b.fill(0, 0, 100);
      b.write("/usr/bin/other", 0);
    }),
    mutate((b) => {
      b[156] = 50;
      b.write("/outside", 157);
    }),
    mutate((b) => {
      b.write("0004777\0", 100, "ascii");
    }),
    gzipSync(Buffer.concat([tar.subarray(0, 512), tar])),
  ])
    assert.throws(() => readTarGz(bad));
});

test("ELF dynamic dependencies must be supplied by declared libc6/libgcc-s1 packages", () => {
  const binary = execFileSync(
    "tar",
    [
      "-xOzf",
      new URL(
        "../public/install/mozhi-3.12.0-linux-x86_64.tar.gz",
        import.meta.url,
      ).pathname,
      "mozhi/linux-x86_64/bin/mz",
    ],
    { maxBuffer: 16777216 },
  );
  validateRuntimeDependencies(binary, "amd64");
  const changed = Buffer.from(binary),
    at = changed.indexOf(Buffer.from("libgcc_s.so.1"));
  assert.ok(at >= 0);
  const high = Buffer.from(binary);
  high[at] |= 0x80;
  assert.throws(() => validateRuntimeDependencies(high, "amd64"));
  changed.write("libfake_.so.1", at, "ascii");
  assert.throws(
    () => validateRuntimeDependencies(changed, "amd64"),
    /undeclared_apt_runtime_dependency/,
  );
});
