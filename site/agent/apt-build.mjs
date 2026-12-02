#!/usr/bin/env node
import {
  readFile,
  writeFile,
  mkdir,
  mkdtemp,
  rm,
  chmod,
  utimes,
  readdir,
} from "node:fs/promises";
import { execFileSync } from "node:child_process";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";
import { parseArgs } from "node:util";
import { inspectArchive } from "../server/release-archive.mjs";
import {
  aptAssert,
  aptVersion,
  NATIVE_ARCH,
  sha256,
  inspectDeb,
} from "../server/apt-format.mjs";
export async function buildDeb({
  archive,
  output,
  version,
  arch,
  archiveSha256,
  archiveSize,
  channel = "stable",
  allowExperimental = false,
  epoch = 0,
}) {
  aptVersion(version);
  aptAssert(NATIVE_ARCH[arch]);
  aptAssert(
    channel === "stable" || (allowExperimental && channel === "experimental"),
    "apt_stable_release_required",
  );
  aptAssert(Number.isSafeInteger(epoch) && epoch >= 0);
  const compressed = await readFile(archive);
  aptAssert(
    sha256(compressed) === archiveSha256 && compressed.length === archiveSize,
    "archive_pin_mismatch",
  );
  const inspected = inspectArchive(compressed, NATIVE_ARCH[arch], version);
  const work = await mkdtemp(join(tmpdir(), "mozhi-deb-"));
  const stage = join(work, "package");
  try {
    const binary = execFileSync(
      "tar",
      ["-xOzf", resolve(archive), inspected.executable.path],
      {
        maxBuffer: 16777216,
        env: { ...process.env, TAR_OPTIONS: "", GZIP: "" },
        timeout: 30000,
      },
    );
    aptAssert(sha256(binary) === inspected.executable.sha256);
    const versionData = Buffer.from(
      JSON.stringify({
        package: "mozhi",
        version,
        architecture: arch,
        channel,
        sha256: sha256(binary),
      }) + "\n",
    );
    const content = {
      "usr/bin/mz": binary,
      "usr/bin/mozhi": binary,
      "usr/share/doc/mozhi/copyright": Buffer.from(inspected.notices),
      "usr/share/doc/mozhi/version.json": versionData,
    };
    for (const [path, bytes] of Object.entries(content)) {
      const file = join(stage, path);
      await mkdir(resolve(file, ".."), { recursive: true, mode: 0o755 });
      await writeFile(file, bytes, {
        mode: path.startsWith("usr/bin/") ? 0o755 : 0o644,
      });
    }
    const installed = Math.ceil(
      Object.values(content).reduce((n, b) => n + b.length, 0) / 1024,
    );
    await mkdir(join(stage, "DEBIAN"), { mode: 0o755 });
    await writeFile(
      join(stage, "DEBIAN/control"),
      `Package: mozhi\nVersion: ${version}\nArchitecture: ${arch}\nMaintainer: Mozhi Official\nSection: devel\nPriority: optional\nDepends: libc6 (>= 2.34), libgcc-s1\nInstalled-Size: ${installed}\nDescription: Mozhi native programming language toolchain\n`,
      { mode: 0o644 },
    );
    async function normalize(path) {
      const info = await readdir(path, { withFileTypes: true });
      for (const entry of info) {
        const p = join(path, entry.name);
        if (entry.isDirectory()) {
          await chmod(p, 0o755);
          await normalize(p);
        }
        await utimes(p, epoch, epoch);
      }
      await utimes(path, epoch, epoch);
    }
    await chmod(stage, 0o755);
    await normalize(stage);
    await mkdir(resolve(output, ".."), { recursive: true });
    execFileSync(
      "dpkg-deb",
      [
        "--root-owner-group",
        "--uniform-compression",
        "-Zgzip",
        "-z9",
        "--build",
        stage,
        resolve(output),
      ],
      {
        env: { ...process.env, SOURCE_DATE_EPOCH: String(epoch) },
        timeout: 60000,
        stdio: ["ignore", "pipe", "pipe"],
      },
    );
    const bytes = await readFile(output);
    const description = inspectDeb(bytes, {
      version,
      arch,
      binary_sha256: inspected.executable.sha256,
      binary_size: inspected.executable.size,
      notices: inspected.notices,
      channel,
    });
    return description;
  } finally {
    await rm(work, { recursive: true, force: true });
  }
}
if (
  process.argv[1] &&
  import.meta.url === pathToFileURL(resolve(process.argv[1])).href
) {
  const { values } = parseArgs({
    options: {
      archive: { type: "string" },
      output: { type: "string" },
      version: { type: "string" },
      arch: { type: "string" },
      sha256: { type: "string" },
      size: { type: "string" },
      epoch: { type: "string" },
    },
  });
  const result = await buildDeb({
    archive: values.archive,
    output: values.output,
    version: values.version,
    arch: values.arch,
    archiveSha256: values.sha256,
    archiveSize: Number(values.size),
    epoch: Number(values.epoch ?? 0),
  });
  console.log(JSON.stringify(result));
}
