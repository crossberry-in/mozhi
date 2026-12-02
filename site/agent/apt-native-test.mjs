// Real package-manager operations in disposable state/root ONLY. No sudo,
// system dpkg writes, official signing key, public upload, or fake runtime.
import assert from "node:assert/strict";
import {
  mkdtemp,
  readFile,
  writeFile,
  mkdir,
  rm,
  access,
} from "node:fs/promises";
import { join } from "node:path";
import { tmpdir, userInfo } from "node:os";
import { execFileSync } from "node:child_process";
import * as pgp from "openpgp";
import { buildDeb } from "./apt-build.mjs";
import { sha256 } from "../server/apt-format.mjs";
import { trustedAptKey } from "../server/apt-signatures.mjs";
import { signSnapshot } from "../server/apt-signatures.mjs";
const arch =
  process.arch === "arm64" ? "arm64" : process.arch === "x64" ? "amd64" : null;
assert.ok(arch);
const native = arch === "arm64" ? "linux-aarch64" : "linux-x86_64";
const pin = JSON.parse(
  await readFile(
    new URL("../../installer/website-release.json", import.meta.url),
  ),
).targets[native];
const root = await mkdtemp(join(tmpdir(), "mozhi-apt-native-"));
try {
  const repo = join(root, "repository"),
    dest = join(root, "installed-root"),
    admin = join(root, "dpkg"),
    lists = join(root, "lists"),
    cache = join(root, "cache"),
    empty = join(root, "empty");
  for (const p of [
    repo,
    dest,
    admin,
    lists,
    cache,
    empty,
    join(admin, "updates"),
    join(lists, "partial"),
    join(cache, "archives/partial"),
    join(root, "state"),
    join(root, "log"),
  ])
    await mkdir(p, { recursive: true });
  const liveOrigin = process.env.MOZHI_APT_TEST_ORIGIN;
  let key,
    deb,
    pool,
    version = "3.12.0";
  let sourceURI = `file:${repo}`;
  if (liveOrigin) {
    const origin = new URL(liveOrigin);
    assert.equal(origin.protocol, "https:");
    assert.match(
      origin.hostname,
      /^(?:deploy-preview-\d+--)?cbmz\.netlify\.app$/,
    );
    assert.equal(origin.href, origin.origin + "/");
    execFileSync(
      process.execPath,
      [
        new URL("./apt-live-verify.mjs", import.meta.url).pathname,
        origin.origin,
        process.env.MOZHI_APT_FINGERPRINT,
      ],
      { stdio: "pipe", timeout: 180000 },
    );
    const status = await (
      await fetch(new URL("/api/apt/status", origin), {
        redirect: "error",
        signal: AbortSignal.timeout(55000),
      })
    ).json();
    assert.ok(status.available && status.architectures.includes(arch));
    version = status.version;
    key = await trustedAptKey(
      await (
        await fetch(new URL("/apt/key.gpg", origin), {
          redirect: "error",
          signal: AbortSignal.timeout(55000),
        })
      ).text(),
      process.env.MOZHI_APT_FINGERPRINT,
    );
    sourceURI = origin.origin + "/apt";
  } else {
    deb = join(root, `mozhi_3.12.0_${arch}.deb`);
    const description = await buildDeb({
      archive: new URL(
        `../public/install/mozhi-3.12.0-${native}.tar.gz`,
        import.meta.url,
      ).pathname,
      output: deb,
      version: "3.12.0",
      arch,
      archiveSha256: pin.sha256,
      archiveSize: pin.size,
      channel: "experimental",
      allowExperimental: true,
    });
    const passphrase = "EPHEMERAL TEST ONLY signing passphrase";
    const keys = await pgp.generateKey({
      type: "rsa",
      rsaBits: 2048,
      userIDs: [{ name: "APT NATIVE ISOLATED TEST NOT OFFICIAL" }],
      passphrase,
      format: "armored",
    });
    key = await pgp.readKey({ armoredKey: keys.publicKey });
    const files = await signSnapshot({
      packages: [description],
      architectures: [arch],
      privateKey: keys.privateKey,
      passphrase,
      publicKey: keys.publicKey,
      fingerprint: key.getFingerprint(),
    });
    for (const [path, bytes] of Object.entries(files)) {
      const target = join(repo, "dists/stable", path);
      await mkdir(join(target, ".."), { recursive: true });
      await writeFile(target, bytes);
      if (path.includes("/Packages")) {
        const targetHash = join(
          repo,
          "dists/stable",
          path.split("/").slice(0, -1).join("/"),
          "by-hash/SHA256",
          sha256(bytes),
        );
        await mkdir(join(targetHash, ".."), { recursive: true });
        await writeFile(targetHash, bytes);
      }
    }
    pool = join(repo, description.filename);
    await mkdir(join(pool, ".."), { recursive: true });
    await writeFile(pool, await readFile(deb));
  }
  const keyring = join(root, "test-keyring.gpg");
  await writeFile(keyring, key.write());
  const sources = join(root, "sources.list");
  await writeFile(
    sources,
    `deb [arch=${arch} signed-by=${keyring}] ${sourceURI} stable main\n`,
  );
  // Snapshot actual host dependency records for the shared host runtime libs.
  // Only the private dpkg database and private installation root are modified.
  const status = join(admin, "status");
  const hostStatus = await readFile("/var/lib/dpkg/status", "utf8");
  await writeFile(
    status,
    hostStatus
      .split("\n\n")
      .filter((entry) =>
        /^Package: (?:libc6|libgcc-s1|gcc-\d+-base)$/m.test(entry),
      )
      .join("\n\n") + "\n\n",
  );
  const config = join(root, "apt.conf");
  await writeFile(
    config,
    `Dir::Etc::parts "${empty}";\nDir::Etc::main "${root}/no-system-config";\n`,
  );
  const opts = [
    "-o",
    `Dir::State=${root}/state`,
    "-o",
    `Dir::State::extended_states=${root}/state/extended_states`,
    "-o",
    `Dir::Log=${root}/log`,
    "-o",
    `DPkg::Options::=--log=${root}/log/dpkg.log`,
    "-o",
    `Dir::Etc::sourcelist=${sources}`,
    "-o",
    `Dir::Etc::sourceparts=${empty}`,
    "-o",
    `Dir::State::status=${status}`,
    "-o",
    `Dir::State::lists=${lists}`,
    "-o",
    `Dir::Cache=${cache}`,
    "-o",
    `Dir::Cache::archives=${cache}/archives`,
    "-o",
    `APT::Sandbox::User=${userInfo().username}`,
    "-o",
    `DPkg::Options::=--admindir=${admin}`,
    "-o",
    `DPkg::Options::=--instdir=${dest}`,
    "-o",
    "DPkg::Options::=--force-not-root",
    "-o",
    "APT::Get::AllowUnauthenticated=false",
    "-o",
    "Acquire::AllowInsecureRepositories=false",
    "-o",
    "Acquire::Languages=none",
  ];
  const env = {
    ...process.env,
    APT_CONFIG: config,
    DEBIAN_FRONTEND: "noninteractive",
  };
  const apt = (args) =>
    execFileSync("apt-get", [...opts, ...args], {
      env,
      encoding: "utf8",
      timeout: 60000,
      stdio: ["ignore", "pipe", "pipe"],
    });
  const hostBefore = sha256(await readFile("/var/lib/dpkg/status"));
  apt(["update"]);
  apt(["--no-install-recommends", "-y", "install", "mozhi"]);
  for (const name of ["mz", "mozhi"]) {
    const actual = execFileSync(join(dest, "usr/bin", name), ["--version"], {
      encoding: "utf8",
      timeout: 15000,
    }).trim();
    const match =
      /^Mozhi(?: Native)?(?: version)? v?(\d+\.\d+\.\d+)(?: \([^()]*\))?$/.exec(
        actual,
      );
    assert.equal(match?.[1], version);
  }
  const source = join(root, "hello.mz");
  await writeFile(source, 'echo("APT native test verified")\n');
  assert.equal(
    execFileSync(join(dest, "usr/bin/mz"), ["run", source], {
      encoding: "utf8",
      timeout: 15000,
    }).trim(),
    "APT native test verified",
  );
  apt(["-y", "--only-upgrade", "install", "mozhi"]); // real no-op upgrade with the one available genuine release
  apt(["-y", "remove", "mozhi"]);
  await assert.rejects(access(join(dest, "usr/bin/mz")));
  await assert.rejects(access(join(dest, "usr/bin/mozhi")));
  assert.equal(sha256(await readFile("/var/lib/dpkg/status")), hostBefore);
  if (!liveOrigin) {
    // APT must reject package bytes that disagree with the signed index.
    const corrupt = Buffer.from(await readFile(deb));
    corrupt[corrupt.length - 1] ^= 1;
    await writeFile(pool, corrupt);
    let badPackage = false;
    try {
      apt(["-y", "install", "mozhi"]);
    } catch {
      badPackage = true;
    }
    assert.equal(badPackage, true);
    await assert.rejects(access(join(dest, "usr/bin/mz")));
    await writeFile(pool, await readFile(deb));
    let missing = false;
    try {
      apt(["-y", "install", "mozhi-package-that-does-not-exist"]);
    } catch {
      missing = true;
    }
    assert.equal(missing, true);
    // Tamper with signed metadata and prove apt rejects it, never trusted=yes.
    await writeFile(
      join(repo, "dists/stable/InRelease"),
      Buffer.from("unsigned invalid metadata\n"),
    );
    let rejected = false;
    try {
      apt(["update"]);
    } catch {
      rejected = true;
    }
    assert.equal(rejected, true);
  }
  console.log(
    JSON.stringify({
      result: "real_isolated_apt_operations_passed",
      architecture: arch,
      source_runtime: liveOrigin
        ? `real published stable ${version}`
        : "unchanged experimental 3.12.0",
      signature: liveOrigin
        ? "pinned deployed signing key"
        : "real ephemeral test key",
      apt_update: true,
      apt_install: true,
      commands: ["mz --version", "mozhi --version"],
      smoke: true,
      apt_upgrade: "no-op; second genuine release unavailable",
      apt_remove: true,
      tampered_signature_rejected: !liveOrigin,
      package_checksum_rejection: !liveOrigin,
      missing_package_rejection: !liveOrigin,
      host_dpkg_unchanged: true,
      production_publication: false,
    }),
  );
} finally {
  await rm(root, { recursive: true, force: true });
}
