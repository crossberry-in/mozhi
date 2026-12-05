// mzpm Cloud — registry signing.
// Every published artifact gets an Ed25519 signature over a canonical
// manifest descriptor, produced server-side with the protected registry key.
// The public key is served at /mzpm/api/v1/registry and pinned in the CLI.
import { createPrivateKey, createPublicKey, createHash, sign as cryptoSign, verify as cryptoVerify } from "node:crypto";

let cachedPriv = null;
let cachedPubPem = null;

function envKey() {
  return (
    process.env.MZPM_SIGNING_KEY ||            // "-----BEGIN PRIVATE KEY----- ..." (newlines as \n or spaces)
    process.env.MZPM_SIGNING_PRIVATE_KEY ||
    ""
  ).trim();
}

function loadPrivate() {
  if (!cachedPriv) {
    let pem = envKey();
    if (!pem) throw Object.assign(new Error("registry signing key not configured"), { code: "signing_unconfigured", status: 500 });
    if (!pem.includes("\n")) {
      if (pem.includes("\\n")) {
        // Literal \n escape form (env vars injected as single-line strings).
        pem = pem.replace(/\\n/g, "\n");
      } else if (!pem.startsWith("-")) {
        // Bare base64 DER (PKCS8) form — wrap it into a PEM.
        pem = `-----BEGIN PRIVATE KEY-----\n${pem}\n-----END PRIVATE KEY-----`;
      } else {
        // Collapse the single-line space form back into a PEM.
        pem = pem.replace(/ /g, "\n");
      }
    }
    cachedPriv = createPrivateKey(pem);
  }
  return cachedPriv;
}

export function publicKeyPem() {
  if (!cachedPubPem) {
    cachedPubPem = createPublicKey(loadPrivate()).export({ type: "spki", format: "pem" }).toString();
  }
  return cachedPubPem;
}

export function keyId() {
  const der = createPublicKey(loadPrivate()).export({ type: "spki", format: "der" });
  return createHash("sha256").update(der).digest("hex").slice(0, 16);
}

// Canonical signing payload — independent of JSON key ordering.
export function canonicalDescriptor(d) {
  const keys = ["name", "version", "sha256", "size", "publisher", "key_id", "timestamp"];
  const sorted = {};
  for (const k of keys.sort()) sorted[k] = d[k] === undefined ? null : d[k];
  return JSON.stringify(sorted);
}

export function signDescriptor(d) {
  const payload = Buffer.from(canonicalDescriptor(d), "utf8");
  // Ed25519 uses the one-shot API; createSign() is not supported for it.
  const signature = cryptoSign(null, payload, loadPrivate()).toString("base64");
  return { payload: payload.toString("utf8"), signature, key_id: keyId() };
}

export function verifyDescriptor(d, signatureB64, pubPem) {
  const payload = Buffer.from(canonicalDescriptor(d), "utf8");
  return cryptoVerify(null, payload, createPublicKey(pubPem), Buffer.from(signatureB64, "base64"));
}
