// Strict in-memory tar reader: never extracts a path or executes archive content.
import { gunzipSync } from "node:zlib";
import { createHash } from "node:crypto";
const sha = (b) => createHash("sha256").update(b).digest("hex");
const bad = () => {
  throw new Error("invalid_release_archive");
};
const text = (b) => {
  const zero = b.indexOf(0);
  const value = zero < 0 ? b : b.subarray(0, zero);
  if (zero >= 0 && b.subarray(zero).some((n) => n !== 0)) bad();
  if (value.some((n) => n < 32 || n > 126)) bad();
  return value.toString("ascii");
};
const octal = (b) => {
  const s = b.toString("ascii").replace(/\0.*$/s, "").trim();
  if (!/^[0-7]+$/.test(s)) bad();
  const n = parseInt(s, 8);
  if (!Number.isSafeInteger(n)) bad();
  return n;
};
export function inspectArchive(bytes, arch, version) {
  if (
    !["linux-x86_64", "linux-aarch64"].includes(arch) ||
    !/^\d+\.\d+\.\d+$/.test(version)
  )
    bad();
  if (bytes.length < 64 || bytes.length > 16777216) bad();
  let tar;
  try {
    tar = gunzipSync(bytes, { maxOutputLength: 33554432 });
  } catch {
    bad();
  }
  if (tar.length % 512) bad();
  const members = new Map();
  let end = false;
  for (let offset = 0; offset < tar.length;) {
    const h = tar.subarray(offset, offset + 512);
    if (h.every((n) => n === 0)) {
      if (
        offset + 1024 > tar.length ||
        tar.subarray(offset).some((n) => n !== 0)
      )
        bad();
      end = true;
      break;
    }
    if (members.size >= 128) bad();
    const checksum = octal(h.subarray(148, 156));
    let actual = 0;
    for (let i = 0; i < 512; i++) actual += i >= 148 && i < 156 ? 32 : h[i];
    if (
      actual !== checksum ||
      !["ustar\0", "ustar "].includes(h.subarray(257, 263).toString("ascii"))
    )
      bad();
    const prefix = text(h.subarray(345, 500));
    const name = (prefix ? prefix + "/" : "") + text(h.subarray(0, 100));
    if (
      !/^mozhi\/[A-Za-z0-9_.-]+(?:\/[A-Za-z0-9_.-]+)*$/.test(name) ||
      name.split("/").some((s) => s === "." || s === "..") ||
      members.has(name)
    )
      bad();
    // No directories, links, devices, pax/GNU overrides or sparse entries.
    if (![0, 48].includes(h[156]) || text(h.subarray(157, 257))) bad();
    const size = octal(h.subarray(124, 136));
    if (size > 16777216 || offset + 512 + size > tar.length) bad();
    const body = tar.subarray(offset + 512, offset + 512 + size);
    const next = offset + 512 + Math.ceil(size / 512) * 512;
    if (tar.subarray(offset + 512 + size, next).some((n) => n !== 0)) bad();
    members.set(name, body);
    offset = next;
  }
  if (!end) bad();
  const raw = members.get("mozhi/manifest.json");
  if (!raw || raw.length > 65536) bad();
  let manifest;
  try {
    manifest = JSON.parse(raw.toString("utf8"));
  } catch {
    bad();
  }
  if (
    manifest.schema !== 1 ||
    manifest.package !== "admin/mozhi" ||
    manifest.version !== version ||
    !Array.isArray(manifest.files) ||
    manifest.files.length !== members.size - 1
  )
    bad();
  const paths = new Set();
  for (const item of manifest.files) {
    if (
      typeof item.path !== "string" ||
      paths.has(item.path) ||
      item.path === "manifest.json"
    )
      bad();
    paths.add(item.path);
    const data = members.get("mozhi/" + item.path);
    if (!data || item.size !== data.length || sha(data) !== item.sha256) bad();
    if (
      item.path !== `${arch}/bin/mz` &&
      !/^common\/[A-Za-z0-9_.\/-]+$/.test(item.path)
    )
      bad();
  }
  for (const path of [
    "common/LICENSE",
    "common/RUST-COPYRIGHT",
    "common/RUST-LICENSE-APACHE",
    "common/RUST-LICENSE-MIT",
    `${arch}/bin/mz`,
  ])
    if (!paths.has(path)) bad();
  const binary = members.get(`mozhi/${arch}/bin/mz`);
  if (
    binary.length < 64 ||
    !binary.subarray(0, 7).equals(Buffer.from([127, 69, 76, 70, 2, 1, 1])) ||
    ![2, 3].includes(binary.readUInt16LE(16)) ||
    binary.readUInt16LE(18) !== (arch === "linux-aarch64" ? 183 : 62)
  )
    bad();
  return {
    executable: {
      path: `mozhi/${arch}/bin/mz`,
      sha256: sha(binary),
      size: binary.length,
    },
    notices: [
      "common/LICENSE",
      "common/RUST-COPYRIGHT",
      "common/RUST-LICENSE-APACHE",
      "common/RUST-LICENSE-MIT",
    ]
      .map((p) => members.get("mozhi/" + p).toString("utf8"))
      .join("\n"),
  };
}
