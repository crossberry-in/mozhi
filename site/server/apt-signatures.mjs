import * as pgp from "openpgp";
import { aptAssert, indexesFor, releaseText, sha256 } from "./apt-format.mjs";
const hashConfig = { preferredHashAlgorithm: pgp.enums.hash.sha256 };
export async function trustedAptKey(armored, fingerprint) {
  aptAssert(
    typeof armored === "string" &&
      armored.length <= 32768 &&
      /^[A-Fa-f0-9]{40,64}$/.test(fingerprint ?? ""),
    "apt_signing_not_configured",
  );
  const key = await pgp.readKey({ armoredKey: armored });
  aptAssert(
    !key.isPrivate() && key.getFingerprint() === fingerprint.toLowerCase(),
    "apt_key_fingerprint_mismatch",
  );
  await key.verifyPrimaryKey();
  return key;
}
async function requireVerified(verification) {
  aptAssert(verification.signatures.length === 1, "invalid_apt_signature");
  await verification.signatures[0].verified;
  const signature = await verification.signatures[0].signature;
  aptAssert(
    signature.packets.every((p) => p.hashAlgorithm === pgp.enums.hash.sha256),
    "apt_signature_requires_sha256",
  );
}
export async function signSnapshot({
  packages,
  architectures,
  privateKey,
  passphrase,
  publicKey,
  fingerprint,
  date = new Date(),
  validUntil = new Date(+date + 7 * 86400000),
}) {
  const publicPart = await trustedAptKey(publicKey, fingerprint);
  let key = await pgp.readPrivateKey({ armoredKey: privateKey });
  aptAssert(!key.isDecrypted(), "apt_private_key_must_be_encrypted");
  aptAssert(
    typeof passphrase === "string" && passphrase.length >= 16,
    "apt_signing_passphrase_required",
  );
  key = await pgp.decryptKey({ privateKey: key, passphrase });
  aptAssert(key.getFingerprint() === publicPart.getFingerprint());
  const indexes = indexesFor(packages, architectures);
  const release = releaseText(indexes, architectures, date, validUntil);
  const inRelease = await pgp.sign({
    message: await pgp.createCleartextMessage({ text: release }),
    signingKeys: key,
    format: "armored",
    config: hashConfig,
  });
  const detached = await pgp.sign({
    message: await pgp.createMessage({ binary: Buffer.from(release) }),
    signingKeys: key,
    detached: true,
    format: "armored",
    config: hashConfig,
  });
  return {
    ...indexes,
    Release: Buffer.from(release),
    InRelease: Buffer.from(inRelease),
    "Release.gpg": Buffer.from(detached),
  };
}
export async function verifySnapshot({
  files,
  packages,
  architectures,
  publicKey,
  fingerprint,
  now = Date.now(),
}) {
  const key = await trustedAptKey(publicKey, fingerprint);
  const expected = indexesFor(packages, architectures);
  aptAssert(
    Object.keys(files).sort().join(",") ===
      [...Object.keys(expected), "Release", "InRelease", "Release.gpg"]
        .sort()
        .join(","),
    "invalid_apt_snapshot_files",
  );
  for (const [path, bytes] of Object.entries(expected))
    aptAssert(
      Buffer.isBuffer(files[path]) && bytes.equals(files[path]),
      "apt_index_mismatch",
    );
  for (const bytes of Object.values(files))
    aptAssert(
      Buffer.isBuffer(bytes) && bytes.length > 0 && bytes.length <= 524288,
      "apt_metadata_size",
    );
  const release = files.Release.toString("utf8");
  const date = /^Date: (.+)$/m.exec(release)?.[1],
    until = /^Valid-Until: (.+)$/m.exec(release)?.[1];
  const start = Date.parse(date),
    end = Date.parse(until);
  aptAssert(
    Number.isFinite(start) &&
      Number.isFinite(end) &&
      start <= now + 300000 &&
      start >= now - 14 * 86400000 &&
      end > now + 60000 &&
      end <= start + 14 * 86400000,
    "apt_metadata_expired_or_future",
  );
  aptAssert(
    release === releaseText(expected, architectures, date, until),
    "apt_release_mismatch",
  );
  const detached = await pgp.readSignature({
    armoredSignature: files["Release.gpg"].toString("utf8"),
  });
  await requireVerified(
    await pgp.verify({
      message: await pgp.createMessage({ binary: files.Release }),
      signature: detached,
      verificationKeys: key,
    }),
  );
  const clear = await pgp.readCleartextMessage({
    cleartextMessage: files.InRelease.toString("utf8"),
  });
  const verified = await pgp.verify({ message: clear, verificationKeys: key });
  await requireVerified(verified);
  aptAssert(
    verified.data.replace(/\r\n/g, "\n").replace(/\n$/, "") ===
      release.replace(/\n$/, ""),
    "apt_inrelease_mismatch",
  );
  return {
    id: sha256(files.Release),
    date: new Date(start).toISOString(),
    valid_until: new Date(end).toISOString(),
    fingerprint: key.getFingerprint(),
  };
}
