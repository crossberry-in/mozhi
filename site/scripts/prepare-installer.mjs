// Validate exact native-CI-built deployment assets. Never compile/download
// installer source, resolve latest, use credentials or manufacture binaries.
// Also emits the CDN fallback metadata document (public/install/metadata.json)
// from the pinned archives, so the shell installer can recover when the
// distribution API is unreachable. No executable is run during the build.
import { createHash } from "node:crypto";
import { readFileSync, readdirSync, writeFileSync } from "node:fs";
import { gunzipSync } from "node:zlib";
import { resolve } from "node:path";

const root = resolve(new URL("../", import.meta.url).pathname);
const release = JSON.parse(
  readFileSync(resolve(root, "lib/install-release.json"), "utf8"),
);
const hash = (b) => createHash("sha256").update(b).digest("hex");
if (release.version !== "3.12.0" || release.installerVersion !== "0.3.1")
  throw new Error("Unexpected release identity");

// Minimal pure-JS tar reader for the pinned gzip archives (no tar execution).
function readArchiveMembers(path) {
  const raw = gunzipSync(readFileSync(path));
  const members = {};
  let off = 0;
  while (off + 512 <= raw.length) {
    const block = raw.subarray(off, off + 512);
    if (block.every((b) => b === 0)) break;
    const nameEnd = block.indexOf(0, 0);
    const name = block.subarray(0, nameEnd).toString("utf8");
    const sizeText = block
      .subarray(124, 136)
      .toString("utf8")
      .replace(/\0.*$/, "")
      .trim();
    const size = parseInt(sizeText, 8);
    if (
      !Number.isSafeInteger(size) ||
      size < 0 ||
      off + 512 + size > raw.length
    )
      throw new Error("Corrupt tar member header in pinned archive");
    const type = String.fromCharCode(block[156] || 48);
    if (type === "0" || type === "\0") {
      members[name] = raw.subarray(off + 512, off + 512 + size);
    }
    off += 512 + Math.ceil(size / 512) * 512;
  }
  return members;
}

const expected = [];
const runtimeMeta = {};
for (const [target, machine] of [
  ["linux-x86_64", 62],
  ["linux-aarch64", 183],
]) {
  const item = release.installers[target],
    runtime = release.targets[target];
  const path = `/install/${target}.bin`;
  if (
    item.path !== path ||
    item.url !== `https://cbmozhi.netlify.app${path}` ||
    !/^[a-f0-9]{64}$/.test(item.sha256) ||
    item.size < 64 ||
    item.size > 16777216
  )
    throw new Error("Invalid native installer pins");
  const bytes = readFileSync(resolve(root, "public" + path));
  if (
    bytes.length !== item.size ||
    hash(bytes) !== item.sha256 ||
    !bytes.subarray(0, 7).equals(Buffer.from([127, 69, 76, 70, 2, 1, 1])) ||
    bytes.readUInt16LE(18) !== machine
  )
    throw new Error("Compiled installer SHA256/ELF verification failed");
  const name = `mozhi-3.12.0-${target}.tar.gz`;
  if (
    runtime.url !== `https://cbmozhi.netlify.app/install/${name}` ||
    runtime.version !== release.version ||
    !/^[a-f0-9]{64}$/.test(runtime.sha256) ||
    runtime.size <= 0 ||
    runtime.size > 8388608
  )
    throw new Error("Invalid runtime pins");
  const archivePath = resolve(root, "public/install", name);
  const archive = readFileSync(archivePath);
  if (
    archive.length !== runtime.size ||
    hash(archive) !== runtime.sha256 ||
    archive[0] !== 31 ||
    archive[1] !== 139
  )
    throw new Error("Native runtime archive SHA256 verification failed");
  // Verify the pinned runtime binary inside the archive against the reviewed
  // pin (install-release.json runtimeBinaries) and the archive manifest.
  const members = readArchiveMembers(archivePath);
  const mzPath = `mozhi/${target}/bin/mz`;
  const mz = members[mzPath];
  if (!mz) throw new Error(`Pinned archive is missing ${mzPath}`);
  const pin = release.runtimeBinaries?.[target];
  if (
    !pin ||
    mz.length !== pin.size ||
    hash(mz) !== pin.sha256 ||
    mz.length < 64 ||
    !mz.subarray(0, 7).equals(Buffer.from([127, 69, 76, 70, 2, 1, 1])) ||
    mz.readUInt16LE(18) !== machine
  )
    throw new Error(`Runtime binary pin mismatch for ${target}`);
  const manifestText = members["mozhi/manifest.json"]?.toString("utf8");
  if (manifestText) {
    const manifest = JSON.parse(manifestText);
    if (manifest.version !== release.version)
      throw new Error("Archive manifest version mismatch");
    const entry = manifest.files?.find((f) => f.path === `${target}/bin/mz`);
    if (entry && (entry.sha256 !== pin.sha256 || entry.size !== pin.size))
      throw new Error(`Archive manifest pin mismatch for ${target}`);
    const licenseEntry = manifest.files?.find(
      (f) => f.path === "common/LICENSE",
    );
    if (licenseEntry) {
      const license = members["mozhi/common/LICENSE"];
      if (
        license.length !== licenseEntry.size ||
        hash(license) !== licenseEntry.sha256
      )
        throw new Error("Archive LICENSE manifest pin mismatch");
    }
  }
  runtimeMeta[target] = {
    filename: `${target}.bin`,
    url: `/${release.version}/${target}.bin`,
    sha256: pin.sha256,
    size: pin.size,
  };
  expected.push(target + ".bin", name);
  console.log(`Verified native-CI-built release assets: ${target}`);
}
const checksumText = Object.entries(release.installers)
  .map(([target, item]) => `${item.sha256}  ${target}.bin\n`)
  .join("");
if (
  readFileSync(resolve(root, "public/install/SHA256SUMS"), "utf8") !==
  checksumText
)
  throw new Error("Installer SHA256SUMS does not match release pins");
expected.push("SHA256SUMS");

// CDN fallback metadata: byte-identical serving contract to the distribution
// API's /api/releases/latest, generated from the pinned archives.
const licenseText = (() => {
  const members = readArchiveMembers(
    resolve(root, "public/install", `mozhi-3.12.0-linux-x86_64.tar.gz`),
  );
  const license = members["mozhi/common/LICENSE"];
  if (!license || license.length === 0 || license.length > 32768)
    throw new Error("Archive LICENSE unusable for fallback metadata");
  return license.toString("utf8");
})();
const fallbackMetadata = {
  version: release.version,
  release_date: release.generated?.slice(0, 10) ?? "2026-12-01",
  status: "published",
  channel: "experimental",
  release_notes:
    "Mozhi 3.12.0 (experimental native scalar/package-core). Requires Linux glibc >= 2.34 or a musl system able to run the static runtime. This is not a stable release or the full interpreter. Unmodified binaries from the SHA256-pinned official 3.12.0 archives, natively tested on x86_64 and ARM64. See bundled runtime documentation for supported semantics and limitations.",
  license_notices: licenseText,
  architectures: ["linux-aarch64", "linux-x86_64"],
  filenames: ["linux-aarch64.bin", "linux-x86_64.bin"],
  files: runtimeMeta,
  runtime: { smoke_mode: "run", glibc_min: "2.34" },
};
const metadataText = `${JSON.stringify(fallbackMetadata, null, 1)}\n`;
if (Buffer.byteLength(metadataText) > 98304)
  throw new Error("Fallback metadata exceeds the installer parse bound");
writeFileSync(resolve(root, "public/install/metadata.json"), metadataText);
expected.push("metadata.json");

const actual = readdirSync(resolve(root, "public/install")).sort();
if (JSON.stringify(actual) !== JSON.stringify(expected.sort()))
  throw new Error(
    "Unexpected public installation asset (source/scripts forbidden)",
  );
console.log("Generated CDN fallback metadata: public/install/metadata.json");
