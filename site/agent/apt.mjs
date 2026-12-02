#!/usr/bin/env node
// Explicit APT operator commands. No secrets in argv, stdout or deployed files.
import { parseArgs } from "node:util";
import { readFile, writeFile, mkdir } from "node:fs/promises";
import { resolve, join } from "node:path";
import * as pgp from "openpgp";
import { buildDeb } from "./apt-build.mjs";
import {
  APT_ARCHES,
  NATIVE_ARCH,
  aptAssert,
  aptVersion,
  sha256,
  inspectDeb,
} from "../server/apt-format.mjs";
import {
  signSnapshot,
  verifySnapshot,
  trustedAptKey,
} from "../server/apt-signatures.mjs";
const { values, positionals } = parseArgs({
  allowPositionals: true,
  options: {
    origin: { type: "string", default: "https://cbmz.netlify.app" },
    release: { type: "string" },
    directory: { type: "string" },
    architectures: { type: "string", default: "amd64,arm64" },
    snapshot: { type: "string" },
    revision: { type: "string" },
  },
});
const command = positionals[0],
  dir = resolve(values.directory ?? "apt-staging");
const origin = new URL(values.origin);
aptAssert(
  origin.protocol === "https:" &&
    /^(?:deploy-preview-\d+--)?cbmz\.netlify\.app$/.test(origin.hostname) &&
    origin.href === origin.origin + "/",
  "trusted_apt_origin_required",
);
const encode = (b) => Buffer.from(b).toString("base64");
const sourceArch = (source, arch) => source.files[NATIVE_ARCH[arch]];
const publicKey = () =>
  Buffer.from(process.env.MOZHI_APT_PUBLIC_KEY_B64 ?? "", "base64").toString(
    "utf8",
  );
async function api(
  path,
  { method = "GET", body, binary = false, optional = false } = {},
) {
  const auth = method !== "GET" ? process.env.MOZHI_APT_ADMIN_TOKEN : undefined;
  if (method !== "GET")
    aptAssert(
      /^[A-Za-z0-9_-]{43,128}$/.test(auth ?? ""),
      "apt_admin_token_required",
    );
  const r = await fetch(new URL(path, origin), {
    method,
    redirect: "error",
    cache: "no-store",
    signal: AbortSignal.timeout(55000),
    headers: {
      ...(auth ? { Authorization: `Bearer ${auth}` } : {}),
      ...(body
        ? {
            "Content-Type": binary
              ? "application/octet-stream"
              : "application/json",
            ...(binary ? { "X-Content-SHA256": sha256(body) } : {}),
          }
        : {}),
    },
    body: body === undefined ? undefined : binary ? body : JSON.stringify(body),
  });
  if (optional && r.status === 404) return r.json();
  if (!r.ok) throw new Error(`APT request failed: HTTP ${r.status}`);
  return binary && method === "GET"
    ? Buffer.from(await r.arrayBuffer())
    : r.json();
}
async function readSource() {
  const source = JSON.parse(await readFile(join(dir, "source.json"), "utf8"));
  aptVersion(source.version);
  aptAssert(
    source.status === "published" && source.channel === "stable",
    "apt_stable_release_required",
  );
  return source;
}
async function artifacts() {
  const source = await readSource();
  const manifest = JSON.parse(
    await readFile(join(dir, "packages.json"), "utf8"),
  );
  aptAssert(
    Array.isArray(manifest.architectures) &&
      manifest.packages.length === manifest.architectures.length,
  );
  const packages = [];
  for (const arch of manifest.architectures) {
    aptAssert(APT_ARCHES.includes(arch));
    const file = sourceArch(source, arch);
    aptAssert(file?.format === "tar.gz");
    const bytes = await readFile(
      join(dir, `mozhi_${source.version}_${arch}.deb`),
    );
    const p = inspectDeb(bytes, {
      version: source.version,
      arch,
      binary_sha256: file.executable.sha256,
      binary_size: file.executable.size,
      notices: source.license_notices,
      channel: "stable",
    });
    const listed = manifest.packages.find((p) => p.architecture === arch);
    aptAssert(listed && listed.sha256 === p.sha256);
    packages.push(p);
  }
  return { source, architectures: manifest.architectures, packages };
}
if (command === "keygen") {
  const passphrase = process.env.MOZHI_APT_KEY_PASSPHRASE;
  aptAssert(
    typeof passphrase === "string" && passphrase.length >= 20,
    "secure_signing_passphrase_required",
  );
  // Must be a new private directory. Never overwrite an existing signing key.
  aptAssert(values.directory, "explicit_private_directory_required");
  await mkdir(dir, { mode: 0o700 });
  const keys = await pgp.generateKey({
    type: "rsa",
    rsaBits: 3072,
    userIDs: [{ name: "Mozhi Official APT Signing" }],
    passphrase,
    keyExpirationTime: 2 * 365 * 86400,
    format: "armored",
  });
  await writeFile(join(dir, "signing.private.asc"), keys.privateKey, {
    mode: 0o600,
    flag: "wx",
  });
  await writeFile(
    join(dir, "revocation.private.asc"),
    keys.revocationCertificate,
    { mode: 0o600, flag: "wx" },
  );
  await writeFile(join(dir, "key.gpg"), keys.publicKey, {
    mode: 0o644,
    flag: "wx",
  });
  const key = await pgp.readKey({ armoredKey: keys.publicKey });
  await writeFile(join(dir, "fingerprint.txt"), key.getFingerprint() + "\n", {
    mode: 0o644,
    flag: "wx",
  });
  console.log(
    JSON.stringify({
      fingerprint: key.getFingerprint(),
      private_material_written: true,
      deploy_private_material: false,
    }),
  );
} else if (command === "prepare") {
  aptAssert(values.release, "reviewed_stable_release_file_required");
  const source = JSON.parse(await readFile(values.release, "utf8"));
  aptVersion(source.version);
  aptAssert(
    source.status === "published" &&
      source.channel === "stable" &&
      source.runtime.glibc_min === "2.34" &&
      source.runtime.smoke_mode === "run",
    "apt_stable_release_required",
  );
  const remote = await api(`/api/releases/${source.version}`);
  aptAssert(
    JSON.stringify(remote) === JSON.stringify(source),
    "reviewed_release_changed",
  );
  const architectures = values.architectures.split(",");
  aptAssert(
    architectures.length >= 1 &&
      architectures.length <= 2 &&
      new Set(architectures).size === architectures.length &&
      architectures.every((a) => APT_ARCHES.includes(a)),
  );
  await mkdir(dir, { recursive: false, mode: 0o700 });
  const packages = [];
  for (const arch of architectures) {
    const file = sourceArch(source, arch);
    aptAssert(
      file?.format === "tar.gz" &&
        file.url === `/${source.version}/${NATIVE_ARCH[arch]}.tar.gz`,
      "verified_release_archive_required",
    );
    const compressed = await api(file.url, { binary: true });
    aptAssert(
      compressed.length === file.size && sha256(compressed) === file.sha256,
    );
    const archive = join(dir, `${arch}.tar.gz`);
    await writeFile(archive, compressed, { mode: 0o600, flag: "wx" });
    packages.push(
      await buildDeb({
        archive,
        output: join(dir, `mozhi_${source.version}_${arch}.deb`),
        version: source.version,
        arch,
        archiveSha256: file.sha256,
        archiveSize: file.size,
        epoch: Math.floor(Date.parse(source.publication_timestamp) / 1000),
      }),
    );
  }
  await writeFile(
    join(dir, "source.json"),
    JSON.stringify(source, null, 2) + "\n",
  );
  await writeFile(
    join(dir, "packages.json"),
    JSON.stringify({ architectures, packages }, null, 2) + "\n",
  );
  console.log(
    JSON.stringify({
      result: "packages_prepared_not_signed_or_published",
      version: source.version,
      architectures,
    }),
  );
} else if (command === "sign") {
  const { architectures, packages } = await artifacts();
  const files = await signSnapshot({
    packages,
    architectures,
    privateKey: Buffer.from(
      process.env.MOZHI_APT_PRIVATE_KEY_B64 ?? "",
      "base64",
    ).toString("utf8"),
    passphrase: process.env.MOZHI_APT_KEY_PASSPHRASE,
    publicKey: publicKey(),
    fingerprint: process.env.MOZHI_APT_FINGERPRINT,
  });
  await verifySnapshot({
    files,
    packages,
    architectures,
    publicKey: publicKey(),
    fingerprint: process.env.MOZHI_APT_FINGERPRINT,
  });
  const root = join(dir, "repository");
  await mkdir(root, { recursive: false });
  for (const [path, bytes] of Object.entries(files)) {
    const file = join(root, "dists/stable", path);
    await mkdir(resolve(file, ".."), { recursive: true });
    await writeFile(file, bytes);
  }
  await writeFile(join(root, "key.gpg"), publicKey());
  for (const p of packages) {
    const file = join(root, p.filename);
    await mkdir(resolve(file, ".."), { recursive: true });
    await writeFile(
      file,
      await readFile(join(dir, p.filename.split("/").at(-1))),
    );
  }
  await writeFile(
    join(dir, "signed.json"),
    JSON.stringify({
      architectures,
      packages,
      files: Object.fromEntries(
        Object.entries(files).map(([p, b]) => [p, encode(b)]),
      ),
    }),
  );
  console.log(
    JSON.stringify({
      result: "signed_not_published",
      fingerprint: process.env.MOZHI_APT_FINGERPRINT,
    }),
  );
} else if (command === "publish") {
  const { architectures, packages } = await artifacts();
  const signed = JSON.parse(await readFile(join(dir, "signed.json"), "utf8"));
  aptAssert(
    JSON.stringify(signed.architectures) === JSON.stringify(architectures) &&
      JSON.stringify(signed.packages) === JSON.stringify(packages),
  );
  const files = Object.fromEntries(
    Object.entries(signed.files).map(([p, b]) => [p, Buffer.from(b, "base64")]),
  );
  await verifySnapshot({
    files,
    packages,
    architectures,
    publicKey: publicKey(),
    fingerprint: process.env.MOZHI_APT_FINGERPRINT,
  });
  const health = await api("/api/health");
  aptAssert(
    health.status === "ok" &&
      health.atomic_catalog_cas === "startup_concurrent_probe_passed",
    "apt_atomic_readiness_required",
  );
  const status = await api("/api/apt/status", { optional: true });
  const key = await trustedAptKey(
    publicKey(),
    process.env.MOZHI_APT_FINGERPRINT,
  );
  aptAssert(
    status.fingerprint === key.getFingerprint() &&
      Number.isSafeInteger(status.revision),
  );
  for (const p of packages) {
    const bytes = await readFile(join(dir, p.filename.split("/").at(-1)));
    const u = await api("/api/apt/uploads", {
      method: "POST",
      body: {
        version: p.version,
        architecture: p.architecture,
        size: p.size,
        sha256: p.sha256,
      },
    });
    for (let part = 0; part < u.part_count; part++)
      await api(`/api/apt/uploads/${u.upload_id}/parts/${part}`, {
        method: "PUT",
        binary: true,
        body: bytes.subarray(part * u.part_size, (part + 1) * u.part_size),
      });
    const stored = await api(`/api/apt/uploads/${u.upload_id}/complete`, {
      method: "POST",
      body: {},
    });
    aptAssert(stored.sha256 === p.sha256);
  }
  const result = await api("/api/apt/publish", {
    method: "POST",
    body: { ...signed, expected_revision: status.revision },
  });
  for (const p of packages)
    aptAssert(
      sha256(await api("/apt/" + p.filename, { binary: true })) === p.sha256,
    );
  console.log(
    JSON.stringify({
      result: "apt_snapshot_published_and_package_hashes_verified",
      ...result,
    }),
  );
} else if (command === "rollback") {
  aptAssert(
    /^[a-f0-9]{64}$/.test(values.snapshot ?? "") &&
      /^\d+$/.test(values.revision ?? ""),
    "snapshot_and_expected_revision_required",
  );
  console.log(
    JSON.stringify(
      await api("/api/apt/rollback", {
        method: "POST",
        body: {
          snapshot: values.snapshot,
          expected_revision: Number(values.revision),
        },
      }),
    ),
  );
} else throw new Error("Commands: keygen, prepare, sign, publish, rollback");
