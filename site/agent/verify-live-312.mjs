// Read-only live verification; execute only archive-pinned native runtime bytes.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { readFile, mkdtemp, writeFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
const [origin, arch] = process.argv.slice(2);
const trusted = new URL(origin);
assert.equal(trusted.protocol, "https:");
assert.match(trusted.hostname, /^(?:deploy-preview-\d+--)?cbmz\.netlify\.app$/);
assert.equal(trusted.href, trusted.origin + "/");
assert.equal(arch, process.arch === "arm64" ? "linux-aarch64" : "linux-x86_64");
assert.equal(process.platform, "linux");
const root = fileURLToPath(new URL("../../", import.meta.url));
const pin = JSON.parse(
  await readFile(join(root, "installer/website-release.json")),
).targets[arch];
const archive = join(root, `site/public/install/mozhi-3.12.0-${arch}.tar.gz`);
const sha = (b) => createHash("sha256").update(b).digest("hex");
const compressed = await readFile(archive);
assert.equal(compressed.length, pin.size);
assert.equal(sha(compressed), pin.sha256);
const manifest = JSON.parse(
  execFileSync("tar", ["-xOzf", archive, "mozhi/manifest.json"]),
);
const entry = manifest.files.find((f) => f.path === `${arch}/bin/mz`);
assert.ok(entry);
const dir = await mkdtemp(join(tmpdir(), "mozhi-live-312-"));
try {
  for (const prefix of ["3.12.0", "latest"]) {
    const response = await fetch(new URL(`/${prefix}/${arch}.tar.gz`, origin), {
      redirect: "error",
      signal: AbortSignal.timeout(55000),
    });
    assert.equal(response.status, 200);
    const downloaded = Buffer.from(await response.arrayBuffer());
    assert.equal(downloaded.length, pin.size);
    assert.equal(sha(downloaded), pin.sha256);
    const archiveFile = join(dir, "release.tar.gz");
    await writeFile(archiveFile, downloaded);
    const bytes = execFileSync(
      "tar",
      ["-xOzf", archiveFile, `mozhi/${arch}/bin/mz`],
      { maxBuffer: 16777216 },
    );
    assert.equal(bytes.length, entry.size);
    assert.equal(sha(bytes), entry.sha256);
    assert.equal(bytes.readUInt16LE(18), arch === "linux-aarch64" ? 183 : 62);
    const file = join(dir, "mz");
    await writeFile(file, bytes, { mode: 0o700 });
    const version = execFileSync(file, ["--version"], {
      encoding: "utf8",
      timeout: 15000,
    }).trim();
    assert.match(
      version,
      /^Mozhi(?: Native)?(?: version)? v?3\.12\.0(?: \([^()]*\))?$/,
    );
    const source = join(dir, "check.mz");
    await writeFile(source, 'echo("Mozhi live download verified")\n');
    const output = execFileSync(file, ["run", source], {
      encoding: "utf8",
      timeout: 15000,
    }).trim();
    assert.equal(output, "Mozhi live download verified");
    console.log(
      JSON.stringify({
        check: "native_live_download",
        origin,
        prefix,
        architecture: arch,
        version,
        size: bytes.length,
        sha256: sha(bytes),
        smoke: "passed",
      }),
    );
  }
} finally {
  await rm(dir, { recursive: true, force: true });
}
