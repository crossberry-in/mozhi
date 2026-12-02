// Read-only verification of a REAL deployed signed repository. Not a simulation.
import {
  APT_ARCHES,
  NATIVE_ARCH,
  aptAssert,
  parseControl,
  sha256,
  inspectDeb,
} from "../server/apt-format.mjs";
import { verifySnapshot, trustedAptKey } from "../server/apt-signatures.mjs";
const [base, fingerprint] = process.argv.slice(2),
  origin = new URL(base);
aptAssert(
  origin.protocol === "https:" &&
    /^(?:deploy-preview-\d+--)?cbmz\.netlify\.app$/.test(origin.hostname) &&
    origin.href === origin.origin + "/",
);
async function bytes(path, max = 16777216) {
  const r = await fetch(new URL(path, origin), {
    redirect: "error",
    cache: "no-store",
    signal: AbortSignal.timeout(55000),
  });
  aptAssert(r.status === 200, "apt_live_endpoint_failed");
  const chunks = [];
  let total = 0;
  for await (const chunk of r.body) {
    total += chunk.length;
    aptAssert(total <= max);
    chunks.push(Buffer.from(chunk));
  }
  return Buffer.concat(chunks);
}
const publicKey = (await bytes("/apt/key.gpg", 32768)).toString("utf8");
await trustedAptKey(publicKey, fingerprint);
const status = JSON.parse(await bytes("/api/apt/status", 65536));
aptAssert(status.available && status.fingerprint === fingerprint.toLowerCase());
const files = {},
  packages = [];
for (const arch of status.architectures) {
  aptAssert(APT_ARCHES.includes(arch));
  for (const name of ["Packages", "Packages.gz"]) {
    const path = `main/binary-${arch}/${name}`;
    files[path] = await bytes("/apt/dists/stable/" + path, 524288);
    aptAssert(
      sha256(
        await bytes(
          `/apt/dists/stable/main/binary-${arch}/by-hash/SHA256/${sha256(files[path])}`,
          524288,
        ),
      ) === sha256(files[path]),
    );
  }
  for (const stanza of files[`main/binary-${arch}/Packages`]
    .toString("utf8")
    .trim()
    .split("\n\n")) {
    const f = parseControl(stanza);
    aptAssert(f.Package === "mozhi" && f.Architecture === arch);
    packages.push({
      version: f.Version,
      architecture: arch,
      filename: f.Filename,
      size: Number(f.Size),
      sha256: f.SHA256,
      installed_size: Number(f["Installed-Size"]),
    });
  }
}
for (const name of ["Release", "Release.gpg", "InRelease"])
  files[name] = await bytes("/apt/dists/stable/" + name, 524288);
await verifySnapshot({
  files,
  packages,
  architectures: status.architectures,
  publicKey,
  fingerprint,
});
for (const p of packages) {
  const deb = await bytes("/apt/" + p.filename);
  aptAssert(deb.length === p.size && sha256(deb) === p.sha256);
  const source = JSON.parse(await bytes(`/api/releases/${p.version}`, 98304));
  aptAssert(source.status === "published" && source.channel === "stable");
  const file = source.files[NATIVE_ARCH[p.architecture]];
  aptAssert(file?.format === "tar.gz");
  inspectDeb(deb, {
    version: p.version,
    arch: p.architecture,
    binary_sha256: file.executable.sha256,
    binary_size: file.executable.size,
    notices: source.license_notices,
    channel: "stable",
  });
}
console.log(
  JSON.stringify({
    result: "live_signed_apt_repository_verified",
    origin: origin.origin,
    fingerprint,
    version: status.version,
    architectures: status.architectures,
    packages: packages.map(({ filename, sha256 }) => ({ filename, sha256 })),
    note: "Read-only cryptographic verification; this command does not perform a native apt install.",
  }),
);
