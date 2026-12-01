// Workspace/terminal release operation; requires explicit --publish approval.
import assert from "node:assert/strict";
import { createHash, randomUUID } from "node:crypto";
import { execFileSync } from "node:child_process";
import { readFile, writeFile, mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const origin = process.argv[2];
assert.ok(
  [
    "https://cbmz.netlify.app",
    "https://deploy-preview-13--cbmz.netlify.app",
  ].includes(origin),
  "Expected explicit official production or PR13 preview origin",
);
assert.equal(
  process.argv[3],
  "--publish",
  "Explicit --publish approval required",
);
const root = fileURLToPath(new URL("../../", import.meta.url));
const sha = (b) => createHash("sha256").update(b).digest("hex");
const pinned = JSON.parse(
  await readFile(join(root, "installer/website-release.json")),
);
assert.equal(pinned.version, "3.12.0");
const notes =
  "Mozhi 3.12.0 (experimental native scalar/package-core). Requires Linux glibc >= 2.34. This is not a stable release or the full interpreter. Unmodified binaries from the SHA256-pinned official 3.12.0 archives, natively tested on x86_64 and ARM64. See bundled runtime documentation for supported semantics and limitations.";
const tmp = await mkdtemp(join(tmpdir(), "mozhi-release-312-"));
async function json(path, options = {}) {
  const url = new URL(path, origin);
  url.searchParams.set("release_check", randomUUID());
  const r = await fetch(url, {
    cache: "no-store",
    ...options,
    redirect: "error",
    signal: AbortSignal.timeout(55000),
  });
  assert.equal(r.status, 200, `${path}: HTTP ${r.status}`);
  return r.json();
}
function client(command, extra = []) {
  const output = execFileSync(
    process.execPath,
    [
      join(root, "site/agent/releases.mjs"),
      command,
      "--version",
      "3.12.0",
      "--origin",
      origin,
      ...extra,
    ],
    { stdio: ["ignore", "pipe", "inherit"], encoding: "utf8", timeout: 240000 },
  );
  const result = JSON.parse(output);
  console.log(
    `::notice title=Release ${command} response::${JSON.stringify({ version: result.version, status: result.status, files: result.files })}`,
  );
  return result;
}
try {
  // Preflight all archive bytes and legal notices before making any mutation.
  const binaries = {};
  let notices;
  for (const [arch, pin] of Object.entries(pinned.targets)) {
    const archive = join(
      root,
      `site/public/install/mozhi-3.12.0-${arch}.tar.gz`,
    );
    const bytes = await readFile(archive);
    assert.equal(bytes.length, pin.size);
    assert.equal(sha(bytes), pin.sha256);
    const member = (name) =>
      execFileSync("tar", ["-xOzf", archive, `mozhi/${name}`], {
        maxBuffer: 16777216,
      });
    const manifest = JSON.parse(member("manifest.json"));
    assert.equal(manifest.version, "3.12.0");
    const entry = manifest.files.find((f) => f.path === `${arch}/bin/mz`);
    assert.ok(entry);
    const binary = member(entry.path);
    assert.equal(binary.length, entry.size);
    assert.equal(sha(binary), entry.sha256);
    assert.deepEqual([...binary.subarray(0, 7)], [127, 69, 76, 70, 2, 1, 1]);
    assert.equal(binary.readUInt16LE(18), arch === "linux-aarch64" ? 183 : 62);
    const legal = [
      "common/LICENSE",
      "common/RUST-COPYRIGHT",
      "common/RUST-LICENSE-APACHE",
      "common/RUST-LICENSE-MIT",
    ]
      .map((path) => {
        const text = member(path);
        const item = manifest.files.find((f) => f.path === path);
        assert.ok(item);
        assert.equal(sha(text), item.sha256);
        return text.toString("utf8");
      })
      .join("\n");
    if (notices !== undefined) assert.equal(legal, notices);
    notices = legal;
    const file = join(tmp, `${arch}.bin`);
    await writeFile(file, binary);
    binaries[arch] = { file, sha256: sha(binary), size: binary.length };
  }
  assert.ok(
    notices.length <= 32768,
    "Complete license notices must fit without truncation",
  );
  await writeFile(join(tmp, "notes.txt"), notes);
  await writeFile(join(tmp, "notices.txt"), notices);
  execFileSync(process.execPath, [join(root, "site/agent/probe.mjs"), origin], {
    stdio: "inherit",
    timeout: 180000,
  });
  const before = await fetch(
    new URL(
      `/api/releases/3.12.0?draft=1&release_check=${randomUUID()}`,
      origin,
    ),
    {
      cache: "no-store",
      redirect: "error",
      signal: AbortSignal.timeout(55000),
    },
  );
  assert.ok([200, 404].includes(before.status));
  const existing = before.status === 200 ? await before.json() : undefined;
  function review(metadata, complete = true) {
    assert.equal(metadata.version, "3.12.0");
    assert.equal(metadata.channel, "experimental");
    assert.equal(metadata.release_notes, notes);
    assert.equal(metadata.license_notices, notices);
    assert.equal(metadata.runtime.smoke_mode, "run");
    for (const [arch, entry] of Object.entries(metadata.files)) {
      assert.ok(binaries[arch]);
      assert.equal(entry.sha256, binaries[arch].sha256);
      assert.equal(entry.size, binaries[arch].size);
    }
    if (complete)
      assert.deepEqual(
        Object.keys(metadata.files).sort(),
        Object.keys(binaries).sort(),
      );
  }
  if (existing) review(existing, existing.status === "published");
  if (existing?.status !== "published") {
    for (const [arch, entry] of Object.entries(binaries)) {
      if (existing?.files[arch]) continue;
      console.log(`::notice title=Upload started::${arch}`);
      const uploaded = client("upload", [
        "--arch",
        arch,
        "--file",
        entry.file,
        "--notes",
        join(tmp, "notes.txt"),
        "--notices",
        join(tmp, "notices.txt"),
        "--channel",
        "experimental",
      ]);
      assert.equal(
        uploaded.files[arch]?.sha256,
        entry.sha256,
        `${arch} missing from upload-complete response`,
      );
      const persisted = await json("/api/releases/3.12.0?draft=1");
      console.log(
        `::notice title=Persisted draft files::${Object.keys(persisted.files).join(",")}`,
      );
      assert.equal(
        persisted.files[arch]?.sha256,
        entry.sha256,
        `${arch} missing from subsequent metadata read`,
      );
    }
    const draft = await json("/api/releases/3.12.0?draft=1");
    assert.equal(draft.status, "draft");
    review(draft);
    client("publish");
  }
  const published = await json("/api/releases/3.12.0");
  review(published);
  assert.equal(published.status, "published");
  assert.equal((await json("/api/releases/latest")).version, "3.12.0");
  for (const [arch, entry] of Object.entries(binaries)) {
    for (const prefix of ["3.12.0", "latest"]) {
      const r = await fetch(new URL(`/${prefix}/${arch}.bin`, origin), {
        redirect: "error",
        signal: AbortSignal.timeout(55000),
      });
      assert.equal(r.status, 200);
      // Netlify can omit Content-Length on a streamed response. Never infer
      // successful transfer from headers alone: require exact bytes AND SHA256.
      const length = r.headers.get("content-length");
      if (length !== null) assert.equal(Number(length), entry.size);
      const bytes = Buffer.from(await r.arrayBuffer());
      assert.equal(
        bytes.length,
        entry.size,
        `${prefix}/${arch}: downloaded size`,
      );
      assert.equal(sha(bytes), entry.sha256);
      console.log(
        JSON.stringify({
          check: "download",
          prefix,
          architecture: arch,
          size: bytes.length,
          sha256: sha(bytes),
          content_length_header: length,
        }),
      );
    }
  }
  console.log(
    JSON.stringify({
      result: "published_and_downloads_verified",
      origin,
      version: "3.12.0",
      channel: "experimental",
      files: Object.fromEntries(
        Object.entries(binaries).map(([a, b]) => [
          a,
          { sha256: b.sha256, size: b.size },
        ]),
      ),
    }),
  );
} catch (error) {
  // Surface a bounded failure in GitHub check annotations as well as logs.
  // All compared release metadata is public; never include provider secrets.
  const message = String(error.message)
    .slice(0, 1000)
    .replaceAll("%", "%25")
    .replaceAll("\r", "%0D")
    .replaceAll("\n", "%0A");
  console.error(`::error title=3.12.0 publication stopped::${message}`);
  throw error;
} finally {
  await rm(tmp, { recursive: true, force: true });
}
