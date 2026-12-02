// Explicitly approved archive publication/attachment only; never repack binaries.
import assert from "node:assert/strict";
import { createHash, randomUUID } from "node:crypto";
import { execFileSync } from "node:child_process";
import { readFile, writeFile, mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { inspectArchive } from "../server/release-archive.mjs";
const origin = new URL(process.argv[2]);
assert.equal(origin.protocol, "https:");
assert.match(origin.hostname, /^(?:deploy-preview-\d+--)?cbmz\.netlify\.app$/);
assert.equal(origin.href, origin.origin + "/");
assert.equal(
  process.argv[3],
  "--publish",
  "Explicit --publish approval required",
);
const root = fileURLToPath(new URL("../../", import.meta.url));
const pins = JSON.parse(
  await readFile(join(root, "installer/website-release.json")),
);
assert.equal(pins.version, "3.12.0");
const sha = (b) => createHash("sha256").update(b).digest("hex");
const tmp = await mkdtemp(join(tmpdir(), "mozhi-archive-312-"));
async function get(path, optional = false) {
  const url = new URL(path, origin);
  url.searchParams.set("validation", randomUUID());
  const r = await fetch(url, {
    redirect: "error",
    cache: "no-store",
    signal: AbortSignal.timeout(55000),
  });
  if (optional && r.status === 404) return null;
  assert.equal(r.status, 200, `${path}: HTTP ${r.status}`);
  return r.json();
}
function client(command, extra = []) {
  return JSON.parse(
    execFileSync(
      process.execPath,
      [
        join(root, "site/agent/releases.mjs"),
        command,
        "--version",
        "3.12.0",
        "--origin",
        origin.origin,
        ...extra,
      ],
      {
        encoding: "utf8",
        stdio: ["ignore", "pipe", "inherit"],
        timeout: 240000,
      },
    ),
  );
}
try {
  const archives = {};
  let notices;
  for (const [arch, pin] of Object.entries(pins.targets)) {
    const file = join(root, `site/public/install/mozhi-3.12.0-${arch}.tar.gz`);
    const bytes = await readFile(file);
    assert.equal(bytes.length, pin.size);
    assert.equal(sha(bytes), pin.sha256);
    const inspected = inspectArchive(bytes, arch, "3.12.0");
    if (notices !== undefined) assert.equal(inspected.notices, notices);
    notices = inspected.notices;
    archives[arch] = { file, ...pin, executable: inspected.executable };
  }
  assert.ok(notices.length <= 32768);
  // This is a mandatory fail-closed live readiness gate. Never skip on retry.
  execFileSync(
    process.execPath,
    [join(root, "site/agent/probe.mjs"), origin.origin],
    { stdio: "inherit", timeout: 240000 },
  );
  // A backend-only deploy must not switch metadata under an older shell.
  const shellURL = new URL("/install.sh", origin);
  shellURL.searchParams.set("validation", randomUUID());
  const shellResponse = await fetch(shellURL, {
    redirect: "error",
    cache: "no-store",
    signal: AbortSignal.timeout(55000),
  });
  assert.equal(shellResponse.status, 200);
  assert.deepEqual(
    Buffer.from(await shellResponse.arrayBuffer()),
    await readFile(join(root, "site/public/install.sh")),
    "Deploy the exact archive-aware installer before uploading archives",
  );
  const existing = await get("/api/releases/3.12.0?draft=1", true);
  const latestBefore = await get("/api/releases/latest", true);
  const notes =
    existing?.release_notes ??
    "Mozhi 3.12.0 (experimental native scalar/package-core). Requires Linux glibc >= 2.34. This is not a stable release or the full interpreter. Unmodified binaries from the SHA256-pinned official 3.12.0 archives, natively tested on x86_64 and ARM64. See bundled runtime documentation for supported semantics and limitations.";
  if (existing) {
    assert.equal(existing.channel, "experimental");
    assert.equal(existing.license_notices, notices);
    assert.equal(existing.runtime.smoke_mode, "run");
    assert.equal(existing.runtime.glibc_min, "2.34");
    for (const [arch, file] of Object.entries(existing.files)) {
      const expected = archives[arch];
      assert.ok(expected);
      const identity =
        file.format === "tar.gz" ? expected : expected.executable;
      assert.equal(file.sha256, identity.sha256);
      assert.equal(file.size, identity.size);
    }
  }
  await writeFile(join(tmp, "notes.txt"), notes);
  await writeFile(join(tmp, "notices.txt"), notices);
  for (const [arch, item] of Object.entries(archives)) {
    if (existing?.files[arch]?.format === "tar.gz") continue;
    const uploaded = client("upload", [
      "--arch",
      arch,
      "--file",
      item.file,
      "--notes",
      join(tmp, "notes.txt"),
      "--notices",
      join(tmp, "notices.txt"),
      "--channel",
      "experimental",
    ]);
    assert.equal(uploaded.files[arch].sha256, item.sha256);
    assert.deepEqual(uploaded.files[arch].executable, item.executable);
  }
  if (existing?.status !== "published") client("publish");
  const published = await get("/api/releases/3.12.0");
  assert.equal(published.status, "published");
  if (existing?.status === "published") {
    assert.equal(
      published.publication_timestamp,
      existing.publication_timestamp,
    );
    assert.equal(
      (await get("/api/releases/latest"))?.version,
      latestBefore?.version,
      "Archive attachment must not move latest",
    );
  }
  for (const [arch, item] of Object.entries(archives)) {
    assert.equal(published.files[arch].format, "tar.gz");
    assert.equal(published.files[arch].sha256, item.sha256);
    assert.deepEqual(published.files[arch].executable, item.executable);
    const r = await fetch(new URL(`/3.12.0/${arch}.tar.gz`, origin), {
      redirect: "error",
      signal: AbortSignal.timeout(55000),
    });
    assert.equal(r.status, 200);
    const bytes = Buffer.from(await r.arrayBuffer());
    assert.equal(bytes.length, item.size);
    assert.equal(sha(bytes), item.sha256);
  }
  console.log(
    JSON.stringify({
      result: "archive_delivery_verified",
      version: "3.12.0",
      origin: origin.origin,
      legacy_binaries_overwritten: false,
    }),
  );
} finally {
  await rm(tmp, { recursive: true, force: true });
}
