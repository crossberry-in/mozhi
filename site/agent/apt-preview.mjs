// Read-only surface/authorization check, NOT an official APT activation claim.
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import * as pgp from "openpgp";
const origin = new URL(process.argv[2]);
assert.equal(origin.protocol, "https:");
assert.match(origin.hostname, /^deploy-preview-\d+--cbmz\.netlify\.app$/);
assert.equal(origin.href, origin.origin + "/");
async function request(path, method = "GET") {
  const response = await fetch(new URL(path, origin), {
    method,
    redirect: "error",
    cache: "no-store",
    signal: AbortSignal.timeout(55000),
    ...(method === "POST"
      ? { headers: { "Content-Type": "application/json" }, body: "{}" }
      : {}),
  });
  return {
    status: response.status,
    bytes: Buffer.from(await response.arrayBuffer()),
  };
}
const status = await request("/api/apt/status");
assert.ok([200, 404, 503].includes(status.status));
const state = JSON.parse(status.bytes);
assert.ok(
  state.available === true ||
    state.available === false ||
    /^apt_/.test(state.error),
);
const key = await request("/apt/key.gpg");
assert.ok([200, 503].includes(key.status));
if (key.status === 200) {
  const parsed = await pgp.readKey({ armoredKey: key.bytes.toString("utf8") });
  assert.equal(parsed.isPrivate(), false);
} else assert.equal(JSON.parse(key.bytes).error, "apt_signing_not_configured");
const metadata = await request("/apt/dists/stable/InRelease");
assert.ok([200, 404, 503].includes(metadata.status));
if (metadata.status === 200)
  await pgp.readCleartextMessage({
    cleartextMessage: metadata.bytes.toString("utf8"),
  });
else assert.match(JSON.parse(metadata.bytes).error, /^apt_/);
assert.equal(
  (await request("/apt/dists/stable/InRelease", "POST")).status,
  405,
);
const unauth = await request("/api/apt/uploads", "POST");
assert.ok([401, 503].includes(unauth.status));
assert.ok(
  ["apt_authentication_required", "apt_admin_not_configured"].includes(
    JSON.parse(unauth.bytes).error,
  ),
);
const installer = await request("/install.sh");
assert.equal(installer.status, 200);
assert.deepEqual(
  installer.bytes,
  await readFile(new URL("../public/install.sh", import.meta.url)),
);
console.log(
  JSON.stringify({
    result: "preview_surface_and_auth_guard_verified",
    origin: origin.origin,
    status: status.status,
    key: key.status,
    inrelease: metadata.status,
    unauthenticated_admin: unauth.status,
    installer: "unchanged_exact_bytes",
    repository_activated_or_live_install_certified: false,
    next_step: state.available
      ? "Run pinned-fingerprint cryptographic and native live install checks"
      : "Configure approved stable release, signing identity/admin credential and verified atomic storage before activation",
  }),
);
