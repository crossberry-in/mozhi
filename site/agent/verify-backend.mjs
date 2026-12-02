// Live verification only: no release/upload/publish/rollback/delete requests.
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { execFileSync } from "node:child_process";
import { createHash, randomUUID } from "node:crypto";
const origin = new URL(process.argv[2] ?? "https://cbmz.netlify.app");
assert.equal(origin.protocol, "https:");
assert.match(origin.hostname, /^(?:deploy-preview-\d+--)?cbmz\.netlify\.app$/);
assert.equal(origin.origin + "/", origin.href);
const sha = (value) => createHash("sha256").update(value).digest("hex");
async function get(path) {
  const url = new URL(path, origin);
  url.searchParams.set("validation", randomUUID());
  const response = await fetch(url, {
    redirect: "error",
    cache: "no-store",
    signal: AbortSignal.timeout(55000),
  });
  assert.equal(response.status, 200, `${path}: HTTP ${response.status}`);
  return response;
}
const before = await (await get("/api/releases/latest")).json();
assert.equal(before.version, "3.12.0");
assert.equal(before.status, "published");
const health = await Promise.all(
  Array.from({ length: 3 }, async () => {
    const response = await get("/api/health");
    const body = await response.json();
    assert.equal(body.status, "ok");
    assert.equal(body.nxdb, "connected");
    assert.equal(body.binary_storage, "private_startup_round_trip_verified");
    assert.equal(body.atomic_catalog_cas, "startup_concurrent_probe_passed");
    assert.equal(
      response.headers.get("x-mozhi-cas-proof"),
      "returning-owner-v2",
    );
    const request_id = response.headers.get("x-request-id");
    assert.match(request_id, /^[a-f0-9-]{36}$/);
    return { status: response.status, request_id };
  }),
);
assert.equal(new Set(health.map((r) => r.request_id)).size, 3);
const after = await (await get("/api/releases/latest")).json();
assert.deepEqual(
  after,
  before,
  "Readiness verification must never change release metadata/latest",
);
const files = {};
const pins = JSON.parse(
  await readFile(
    new URL("../../installer/website-release.json", import.meta.url),
  ),
);
for (const arch of ["linux-x86_64", "linux-aarch64"]) {
  const archive = new URL(
    `../public/install/mozhi-3.12.0-${arch}.tar.gz`,
    import.meta.url,
  );
  const bytes = await readFile(archive);
  assert.equal(sha(bytes), pins.targets[arch].sha256);
  const manifest = JSON.parse(
    execFileSync("tar", ["-xOzf", archive.pathname, "mozhi/manifest.json"]),
  );
  const expected = manifest.files.find(
    (entry) => entry.path === `${arch}/bin/mz`,
  );
  assert.equal(after.files[arch].format, "tar.gz");
  assert.equal(after.files[arch].sha256, pins.targets[arch].sha256);
  assert.equal(after.files[arch].size, pins.targets[arch].size);
  assert.equal(after.files[arch].executable.sha256, expected.sha256);
  const response = await get(`/3.12.0/${arch}.tar.gz`);
  const binary = Buffer.from(await response.arrayBuffer());
  assert.equal(binary.length, pins.targets[arch].size);
  assert.equal(sha(binary), pins.targets[arch].sha256);
  files[arch] = { size: binary.length, sha256: sha(binary) };
}
const installer = Buffer.from(await (await get("/install.sh")).arrayBuffer());
assert.deepEqual(
  installer,
  await readFile(new URL("../public/install.sh", import.meta.url)),
);
console.log(
  JSON.stringify({
    result: "critical_checks_and_public_endpoints_verified",
    origin: origin.origin,
    health,
    cas_proof: "returning-owner-v2",
    latest: after.version,
    files,
    installer_sha256: sha(installer),
  }),
);
