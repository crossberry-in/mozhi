import test from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync, readdirSync } from "node:fs";
import { resolve, join } from "node:path";

const root = resolve(new URL("../", import.meta.url).pathname);
const release = JSON.parse(
  readFileSync(join(root, "lib/install-release.json"), "utf8"),
);
const hash = (b) => createHash("sha256").update(b).digest("hex");

test("exported /install.sh is the complete dependency-free JSON-parsing entrypoint", () => {
  const source = readFileSync(join(root, "public/install.sh"), "utf8");
  assert.equal(readFileSync(join(root, "out/install.sh"), "utf8"), source);
  assert.ok(source.startsWith("#!/bin/sh\n"));
  assert.ok(!/\bjq\b/.test(source));
  assert.ok(source.includes("json_document()"));
  assert.ok(source.includes('check_receipt "$NEW"'));
});

test("website retains pinned compiled recovery tools for both supported CPUs", () => {
  assert.equal(release.version, "3.12.0");
  const pins = JSON.parse(
    readFileSync(join(root, "../installer/website-release.json"), "utf8"),
  );
  assert.deepEqual(release.targets, pins.targets);
  for (const [target, machine] of [
    ["linux-x86_64", 62],
    ["linux-aarch64", 183],
  ]) {
    const item = release.installers[target];
    assert.equal(item.path, `/install/${target}.bin`);
    assert.equal(item.url, `https://cbmozhi.netlify.app/install/${target}.bin`);
    for (const directory of ["public", "out"]) {
      const bytes = readFileSync(join(root, directory, item.path));
      assert.equal(bytes.length, item.size);
      assert.equal(hash(bytes), item.sha256);
      assert.deepEqual(
        bytes.subarray(0, 7),
        Buffer.from([127, 69, 76, 70, 2, 1, 1]),
      );
      assert.equal(bytes.readUInt16LE(18), machine);
    }
    const html = readFileSync(join(root, "out/install/index.html"), "utf8");
    assert.ok(html.includes(item.sha256));
    assert.ok(html.includes(item.path));
  }
  assert.deepEqual(readdirSync(join(root, "public/install")).sort(), [
    "SHA256SUMS",
    "linux-aarch64.bin",
    "linux-x86_64.bin",
    "metadata.json",
    "mozhi-3.12.0-linux-aarch64.tar.gz",
    "mozhi-3.12.0-linux-x86_64.tar.gz",
  ]);
  const fallbackMeta = JSON.parse(
    readFileSync(join(root, "public/install/metadata.json"), "utf8"),
  );
  assert.equal(fallbackMeta.version, release.version);
  assert.equal(fallbackMeta.status, "published");
  assert.equal(fallbackMeta.runtime.glibc_min, "2.34");
  for (const [target, pin] of Object.entries(release.runtimeBinaries)) {
    assert.equal(fallbackMeta.files[target].sha256, pin.sha256);
    assert.equal(fallbackMeta.files[target].size, pin.size);
    assert.equal(
      fallbackMeta.files[target].url,
      `/${release.version}/${target}.bin`,
    );
  }
  const expectedSums = Object.entries(release.installers)
    .map(([target, item]) => `${item.sha256}  ${target}.bin\n`)
    .join("");
  for (const directory of ["public", "out"]) {
    assert.equal(
      readFileSync(join(root, directory, "install/SHA256SUMS"), "utf8"),
      expectedSums,
    );
  }
  for (const [target, item] of Object.entries(release.targets)) {
    const name = `mozhi-3.12.0-${target}.tar.gz`;
    assert.equal(item.url, `https://cbmozhi.netlify.app/install/${name}`);
    const bytes = readFileSync(join(root, "out/install", name));
    assert.equal(bytes.length, item.size);
    assert.equal(hash(bytes), item.sha256);
  }
});

test("installation entry is HTML, never shell or source, with verified binary commands", () => {
  const html = readFileSync(join(root, "out/install/index.html"), "utf8");
  assert.match(html, /<h1/);
  assert.match(html, /uname -s/);
  assert.match(html, /sha256sum -c -/);
  assert.match(html, /chmod 700/);
  assert.ok(html.includes("https://cbmozhi.netlify.app/install"));
  for (const directory of ["public", "out"]) {
    assert.deepEqual(
      readdirSync(join(root, directory)).filter((name) => name.endsWith(".sh")),
      ["install.sh"],
    );
    assert.match(
      readFileSync(join(root, directory, "install.sh"), "utf8"),
      /^#!\/bin\/sh/,
    );
  }
  assert.ok(
    html.includes("curl -fsSL https://cbmozhi.netlify.app/install.sh | sh"),
  );
  assert.match(
    readFileSync(join(root, "public/_redirects"), "utf8"),
    /^\/install\s+\/install\/index.html\s+200!/,
  );
  const headers = readFileSync(join(root, "public/_headers"), "utf8");
  assert.match(headers, /application\/octet-stream/);
  assert.match(headers, /no-cache, no-transform/);
  assert.match(headers, /Referrer-Policy: strict-origin-when-cross-origin/);
  assert.match(headers, /Permissions-Policy:/);
  assert.match(headers, /Cache-Control: public, max-age=31536000, immutable/);
});
