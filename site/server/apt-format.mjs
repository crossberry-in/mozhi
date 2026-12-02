import { createHash } from "node:crypto";
import { gunzipSync, gzipSync } from "node:zlib";
export const APT_ARCHES = ["amd64", "arm64"];
export const NATIVE_ARCH = { amd64: "linux-x86_64", arm64: "linux-aarch64" };
export const sha256 = (b) => createHash("sha256").update(b).digest("hex");
export const aptAssert = (condition, code = "invalid_apt_data") => {
  if (!condition) throw new Error(code);
};
export function aptVersion(v) {
  aptAssert(
    typeof v === "string" &&
      /^(0|[1-9]\d{0,5})\.(0|[1-9]\d{0,5})\.(0|[1-9]\d{0,5})$/.test(v),
    "invalid_apt_version",
  );
  return v;
}
const ascii = (b) => {
  aptAssert(!b.some((n) => n > 127), "invalid_archive_header");
  return b.toString("ascii");
};
const string = (b) => {
  const z = b.indexOf(0);
  if (z >= 0) aptAssert(b.subarray(z).every((n) => n === 0));
  return ascii(z < 0 ? b : b.subarray(0, z));
};
const octal = (b) => {
  const s = ascii(b).replace(/\0.*$/s, "").trim();
  aptAssert(/^[0-7]+$/.test(s));
  return parseInt(s, 8);
};
export function readTarGz(compressed, max = 67108864) {
  const tar = gunzipSync(compressed, { maxOutputLength: max });
  aptAssert(tar.length % 512 === 0);
  const files = new Map(),
    dirs = new Set();
  let end = false;
  for (let offset = 0; offset < tar.length;) {
    const h = tar.subarray(offset, offset + 512);
    if (h.every((n) => n === 0)) {
      aptAssert(
        offset + 1024 <= tar.length &&
          tar.subarray(offset).every((n) => n === 0),
      );
      end = true;
      break;
    }
    aptAssert(files.size + dirs.size < 128);
    let sum = 0;
    for (let i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? 32 : h[i];
    aptAssert(sum === octal(h.subarray(148, 156)));
    aptAssert(["ustar\0", "ustar "].includes(ascii(h.subarray(257, 263))));
    const prefix = string(h.subarray(345, 500));
    let name = (prefix ? prefix + "/" : "") + string(h.subarray(0, 100));
    if (name.startsWith("./")) name = name.slice(2);
    if (name.endsWith("/")) name = name.slice(0, -1);
    aptAssert(
      (name === "" || /^[A-Za-z0-9_.-]+(?:\/[A-Za-z0-9_.-]+)*$/.test(name)) &&
        !name.split("/").some((s) => s === "." || s === ".."),
    );
    aptAssert(!files.has(name) && !dirs.has(name));
    const mode = octal(h.subarray(100, 108));
    const size = octal(h.subarray(124, 136));
    aptAssert(
      !(mode & 0o7022) && size <= 33554432 && offset + 512 + size <= tar.length,
    );
    aptAssert(
      octal(h.subarray(108, 116)) === 0 && octal(h.subarray(116, 124)) === 0,
    );
    aptAssert(!string(h.subarray(157, 257)));
    if (h[156] === 53) {
      aptAssert(size === 0);
      dirs.add(name);
    } else {
      aptAssert([0, 48].includes(h[156]) && name !== "");
      files.set(name, {
        bytes: tar.subarray(offset + 512, offset + 512 + size),
        mode,
      });
    }
    const next = offset + 512 + Math.ceil(size / 512) * 512;
    aptAssert(tar.subarray(offset + 512 + size, next).every((n) => n === 0));
    offset = next;
  }
  aptAssert(end);
  return { files, dirs };
}
function arMembers(deb) {
  aptAssert(
    deb.length <= 16777216 && deb.subarray(0, 8).toString() === "!<arch>\n",
    "invalid_deb",
  );
  const members = new Map();
  for (let at = 8; at < deb.length;) {
    aptAssert(at + 60 <= deb.length);
    const h = deb.subarray(at, at + 60);
    aptAssert(ascii(h.subarray(58)) === "`\n");
    const name = ascii(h.subarray(0, 16)).trim().replace(/\/$/, "");
    const length = ascii(h.subarray(48, 58)).trim();
    aptAssert(/^\d+$/.test(length) && !members.has(name));
    const size = Number(length);
    aptAssert(size <= 16777216 && at + 60 + size <= deb.length);
    members.set(name, deb.subarray(at + 60, at + 60 + size));
    at += 60 + size;
    if (size % 2) {
      aptAssert(deb[at] === 10);
      at++;
    }
  }
  aptAssert(
    [...members.keys()].join(",") ===
      "debian-binary,control.tar.gz,data.tar.gz",
    "unsupported_deb_structure",
  );
  aptAssert(members.get("debian-binary").toString() === "2.0\n");
  return members;
}
export function parseControl(text) {
  aptAssert(
    Buffer.byteLength(text) <= 8192 &&
      !text.includes("\r") &&
      !text.includes("\0"),
  );
  const result = {};
  let key;
  for (const line of text.trimEnd().split("\n")) {
    if (line.startsWith(" ")) {
      aptAssert(key === "Description");
      result[key] += "\n" + line;
      continue;
    }
    const m = /^([A-Za-z][A-Za-z0-9-]*): (.+)$/.exec(line);
    aptAssert(m && !Object.hasOwn(result, m[1]));
    key = m[1];
    result[key] = m[2];
  }
  return result;
}
// Restrict dynamic dependencies to the declared libc6/libgcc-s1 profile.
// Never infer that an arbitrary publisher's runner has the same libraries as
// an end-user system. Adding a new SONAME requires a reviewed Depends change.
export function validateRuntimeDependencies(binary, arch) {
  const integer = (n) => {
    aptAssert(n <= BigInt(Number.MAX_SAFE_INTEGER));
    return Number(n);
  };
  const offset = integer(binary.readBigUInt64LE(32)),
    entry = binary.readUInt16LE(54),
    count = binary.readUInt16LE(56);
  aptAssert(
    entry === 56 &&
      count > 0 &&
      count <= 128 &&
      offset + entry * count <= binary.length,
    "invalid_apt_elf_program_headers",
  );
  const loads = [];
  let dynamic;
  for (let i = 0; i < count; i++) {
    const p = offset + i * entry,
      type = binary.readUInt32LE(p),
      start = integer(binary.readBigUInt64LE(p + 8)),
      address = integer(binary.readBigUInt64LE(p + 16)),
      size = integer(binary.readBigUInt64LE(p + 32));
    aptAssert(start + size <= binary.length);
    if (type === 1) loads.push({ start, address, size });
    if (type === 2) {
      aptAssert(!dynamic);
      dynamic = { start, size };
    }
    if (type === 3) {
      const expected =
        arch === "arm64"
          ? "/lib/ld-linux-aarch64.so.1\0"
          : "/lib64/ld-linux-x86-64.so.2\0";
      aptAssert(
        binary.subarray(start, start + size).toString("ascii") === expected,
        "unsupported_apt_dynamic_loader",
      );
    }
  }
  if (!dynamic) return;
  aptAssert(dynamic.size % 16 === 0);
  let stringAddress, stringSize;
  const needed = [];
  for (let p = dynamic.start; p < dynamic.start + dynamic.size; p += 16) {
    const tag = binary.readBigInt64LE(p),
      value = integer(binary.readBigUInt64LE(p + 8));
    if (tag === 0n) break;
    aptAssert(tag !== 15n && tag !== 29n, "apt_runtime_search_path_forbidden");
    if (tag === 1n) needed.push(value);
    if (tag === 5n) stringAddress = value;
    if (tag === 10n) stringSize = value;
  }
  aptAssert(
    Number.isSafeInteger(stringAddress) &&
      Number.isSafeInteger(stringSize) &&
      stringSize <= 1048576,
  );
  const load = loads.find(
    (l) =>
      stringAddress >= l.address &&
      stringAddress + stringSize <= l.address + l.size,
  );
  aptAssert(load);
  const strings = binary.subarray(
    load.start + stringAddress - load.address,
    load.start + stringAddress - load.address + stringSize,
  );
  const supplied = new Set([
    "libc.so.6",
    "libm.so.6",
    "libgcc_s.so.1",
    "libpthread.so.0",
    "libdl.so.2",
    "librt.so.1",
    "libutil.so.1",
    "libresolv.so.2",
    arch === "arm64" ? "ld-linux-aarch64.so.1" : "ld-linux-x86-64.so.2",
  ]);
  for (const at of needed) {
    aptAssert(at < strings.length);
    const end = strings.indexOf(0, at);
    aptAssert(
      end >= at && supplied.has(strings.subarray(at, end).toString("ascii")),
      "undeclared_apt_runtime_dependency",
    );
  }
}
export function inspectDeb(deb, expected) {
  aptVersion(expected.version);
  aptAssert(APT_ARCHES.includes(expected.arch));
  const members = arMembers(deb);
  const control = readTarGz(members.get("control.tar.gz"), 65536);
  aptAssert(
    control.files.size === 1 && control.files.has("control"),
    "deb_maintainer_scripts_forbidden",
  );
  const fields = parseControl(
    control.files.get("control").bytes.toString("utf8"),
  );
  aptAssert(
    Object.keys(fields).sort().join(",") ===
      [
        "Package",
        "Version",
        "Architecture",
        "Maintainer",
        "Section",
        "Priority",
        "Depends",
        "Installed-Size",
        "Description",
      ]
        .sort()
        .join(","),
  );
  aptAssert(
    fields.Package === "mozhi" &&
      fields.Version === expected.version &&
      fields.Architecture === expected.arch,
    "deb_identity_mismatch",
  );
  aptAssert(
    fields.Maintainer === "Mozhi Official" &&
      fields.Section === "devel" &&
      fields.Priority === "optional",
  );
  aptAssert(fields.Depends === "libc6 (>= 2.34), libgcc-s1");
  aptAssert(
    /^[1-9]\d{0,5}$/.test(fields["Installed-Size"]) &&
      fields.Description === "Mozhi native programming language toolchain",
  );
  const data = readTarGz(members.get("data.tar.gz"));
  const required = [
    "usr/bin/mz",
    "usr/bin/mozhi",
    "usr/share/doc/mozhi/copyright",
    "usr/share/doc/mozhi/version.json",
  ];
  aptAssert(
    data.files.size === required.length &&
      required.every((p) => data.files.has(p)),
    "invalid_deb_payload",
  );
  for (const dir of data.dirs)
    aptAssert(dir === "" || required.some((p) => p.startsWith(dir + "/")));
  const binary = data.files.get("usr/bin/mz").bytes;
  aptAssert(binary.length >= 64 && binary.length <= 16777216);
  aptAssert(
    binary.subarray(0, 7).equals(Buffer.from([127, 69, 76, 70, 2, 1, 1])) &&
      [2, 3].includes(binary.readUInt16LE(16)) &&
      binary.readUInt16LE(18) === (expected.arch === "arm64" ? 183 : 62),
    "deb_elf_mismatch",
  );
  validateRuntimeDependencies(binary, expected.arch);
  aptAssert(
    data.files.get("usr/bin/mz").mode === 0o755 &&
      data.files.get("usr/bin/mozhi").mode === 0o755,
  );
  aptAssert(binary.equals(data.files.get("usr/bin/mozhi").bytes));
  aptAssert(
    sha256(binary) === expected.binary_sha256 &&
      binary.length === expected.binary_size,
    "deb_release_binary_mismatch",
  );
  aptAssert(
    data.files.get("usr/share/doc/mozhi/copyright").mode === 0o644 &&
      data.files.get("usr/share/doc/mozhi/version.json").mode === 0o644,
  );
  if (expected.notices !== undefined)
    aptAssert(
      data.files.get("usr/share/doc/mozhi/copyright").bytes.toString("utf8") ===
        expected.notices,
      "deb_notices_mismatch",
    );
  const version = JSON.parse(
    data.files.get("usr/share/doc/mozhi/version.json").bytes.toString("utf8"),
  );
  aptAssert(
    version.package === "mozhi" &&
      version.version === expected.version &&
      version.architecture === expected.arch &&
      version.sha256 === expected.binary_sha256,
  );
  if (expected.channel)
    aptAssert(version.channel === expected.channel, "deb_channel_mismatch");
  const installed = Math.ceil(
    [...data.files.values()].reduce((n, f) => n + f.bytes.length, 0) / 1024,
  );
  aptAssert(
    Number(fields["Installed-Size"]) === installed,
    "deb_installed_size_mismatch",
  );
  return {
    version: expected.version,
    architecture: expected.arch,
    size: deb.length,
    sha256: sha256(deb),
    installed_size: installed,
    filename: `pool/main/mozhi_${expected.version}_${expected.arch}.deb`,
    binary_sha256: sha256(binary),
  };
}
export function packagesText(packages, arch) {
  aptAssert(APT_ARCHES.includes(arch));
  return packages
    .filter((p) => p.architecture === arch)
    .sort((a, b) => a.version.localeCompare(b.version))
    .map((p) => {
      aptVersion(p.version);
      aptAssert(
        p.filename === `pool/main/mozhi_${p.version}_${arch}.deb` &&
          /^[a-f0-9]{64}$/.test(p.sha256),
      );
      aptAssert(
        Number.isSafeInteger(p.size) &&
          p.size >= 64 &&
          p.size <= 16777216 &&
          Number.isSafeInteger(p.installed_size),
      );
      return `Package: mozhi\nVersion: ${p.version}\nArchitecture: ${arch}\nMaintainer: Mozhi Official\nSection: devel\nPriority: optional\nDepends: libc6 (>= 2.34), libgcc-s1\nInstalled-Size: ${p.installed_size}\nFilename: ${p.filename}\nSize: ${p.size}\nSHA256: ${p.sha256}\nDescription: Mozhi native programming language toolchain\n\n`;
    })
    .join("");
}
export function indexesFor(packages, architectures) {
  aptAssert(
    architectures.length >= 1 &&
      architectures.length <= 2 &&
      new Set(architectures).size === architectures.length &&
      architectures.every((a) => APT_ARCHES.includes(a)),
  );
  const files = {};
  for (const arch of [...architectures].sort()) {
    aptAssert(
      packages.some((p) => p.architecture === arch),
      "incomplete_apt_snapshot",
    );
    const bytes = Buffer.from(packagesText(packages, arch));
    files[`main/binary-${arch}/Packages`] = bytes;
    files[`main/binary-${arch}/Packages.gz`] = gzipSync(bytes, { level: 9 });
  }
  return files;
}
export function releaseText(files, architectures, date, validUntil) {
  const start = new Date(date),
    end = new Date(validUntil);
  aptAssert(Number.isFinite(+start) && Number.isFinite(+end) && +end > +start);
  return (
    `Origin: Mozhi Official\nLabel: Mozhi Official\nSuite: stable\nCodename: stable\nDate: ${start.toUTCString()}\nValid-Until: ${end.toUTCString()}\nArchitectures: ${[...architectures].sort().join(" ")}\nComponents: main\nDescription: Official Mozhi stable packages\nAcquire-By-Hash: yes\nSHA256:\n` +
    Object.entries(files)
      .sort(([a], [b]) => a.localeCompare(b))
      .map(([path, b]) => ` ${sha256(b)} ${b.length} ${path}\n`)
      .join("")
  );
}
