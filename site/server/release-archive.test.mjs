import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { gunzipSync, gzipSync } from "node:zlib";
import { createHash } from "node:crypto";
import { inspectArchive } from "./release-archive.mjs";
const arch = "linux-x86_64";
const archive = await readFile(
  new URL(
    "../public/install/mozhi-3.12.0-linux-x86_64.tar.gz",
    import.meta.url,
  ),
);
const tar = gunzipSync(archive);
function header(edit) {
  const b = Buffer.from(tar);
  edit(b);
  b.fill(32, 148, 156);
  const sum = b.subarray(0, 512).reduce((a, n) => a + n, 0);
  b.write(sum.toString(8).padStart(6, "0") + "\0 ", 148, "ascii");
  return gzipSync(b);
}
test("both unchanged native release archives have matching archive pins, complete notices and ELF manifest identities", async () => {
  const pins = JSON.parse(
    await readFile(
      new URL("../../installer/website-release.json", import.meta.url),
    ),
  );
  for (const [target, pin] of Object.entries(pins.targets)) {
    const bytes = await readFile(
      new URL(
        `../public/install/mozhi-3.12.0-${target}.tar.gz`,
        import.meta.url,
      ),
    );
    assert.equal(createHash("sha256").update(bytes).digest("hex"), pin.sha256);
    const value = inspectArchive(bytes, target, "3.12.0");
    assert.equal(value.executable.path, `mozhi/${target}/bin/mz`);
    assert.ok(value.notices.length > 32000);
  }
});
test("archive reader rejects checksum corruption, paths, links, metadata overrides, duplicate members and invalid manifests", () => {
  const corrupt = Buffer.from(tar);
  corrupt[0] ^= 1;
  const duplicate = Buffer.concat([tar.subarray(0, 2048), tar]); // first license record = 512 + padded 1070
  const invalid = [
    Buffer.from("not gzip"),
    gzipSync(corrupt),
    gzipSync(duplicate),
    header((b) => {
      b.fill(0, 0, 100);
      b.write("../outside", 0);
    }),
    header((b) => {
      b.fill(0, 0, 100);
      b.write("/absolute/path", 0);
    }),
    header((b) => {
      b[156] = 50;
      b.write("/outside", 157);
    }),
    header((b) => {
      b[156] = 49;
      b.write("mozhi/other", 157);
    }),
    header((b) => {
      b[156] = 120;
    }),
    header((b) => {
      b[156] = 53;
    }),
    gzipSync(Buffer.concat([tar, Buffer.from("extra")])),
    archive.subarray(0, archive.length - 10),
  ];
  for (const value of invalid)
    assert.throws(() => inspectArchive(value, arch, "3.12.0"));
  assert.throws(() => inspectArchive(archive, "linux-aarch64", "3.12.0"));
  assert.throws(() => inspectArchive(archive, arch, "3.99.0"));
});
test("archive expansion is bounded, never materialized on disk", () => {
  const bomb = gzipSync(Buffer.alloc(33554433));
  assert.throws(() => inspectArchive(bomb, arch, "3.12.0"));
});
