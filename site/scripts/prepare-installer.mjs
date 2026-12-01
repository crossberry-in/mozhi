// Validate exact native-CI-built deployment assets. Never compile/download
// installer source, resolve latest, use credentials or manufacture binaries.
import { createHash } from "node:crypto";
import { readFileSync, readdirSync } from "node:fs";
import { resolve } from "node:path";

const root = resolve(new URL("../", import.meta.url).pathname);
const release = JSON.parse(
  readFileSync(resolve(root, "lib/install-release.json"), "utf8"),
);
const hash = (b) => createHash("sha256").update(b).digest("hex");
if (release.version !== "3.12.0" || release.installerVersion !== "0.3.1")
  throw new Error("Unexpected release identity");
const expected = [];
for (const [target, machine] of [
  ["linux-x86_64", 62],
  ["linux-aarch64", 183],
]) {
  const item = release.installers[target],
    runtime = release.targets[target];
  const path = `/install/${target}.bin`;
  if (
    item.path !== path ||
    item.url !== `https://cbmz.netlify.app${path}` ||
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
    runtime.url !== `https://cbmz.netlify.app/install/${name}` ||
    runtime.version !== release.version ||
    !/^[a-f0-9]{64}$/.test(runtime.sha256) ||
    runtime.size <= 0 ||
    runtime.size > 8388608
  )
    throw new Error("Invalid runtime pins");
  const archive = readFileSync(resolve(root, "public/install", name));
  if (
    archive.length !== runtime.size ||
    hash(archive) !== runtime.sha256 ||
    archive[0] !== 31 ||
    archive[1] !== 139
  )
    throw new Error("Native runtime archive SHA256 verification failed");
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
const actual = readdirSync(resolve(root, "public/install")).sort();
if (JSON.stringify(actual) !== JSON.stringify(expected.sort()))
  throw new Error(
    "Unexpected public installation asset (source/scripts forbidden)",
  );
