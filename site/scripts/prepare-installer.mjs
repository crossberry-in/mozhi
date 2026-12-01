import { createHash } from "node:crypto";
import { readFileSync, writeFileSync } from "node:fs";

const installer = readFileSync(
  new URL("../public/install.sh", import.meta.url),
);
const release = JSON.parse(
  readFileSync(new URL("../lib/install-release.json", import.meta.url), "utf8"),
);
for (const value of [
  release.version,
  release.archive.url,
  release.archive.sha256,
  release.terms.sha256,
  ...Object.values(release.targets).map((t) => t.sha256),
]) {
  if (!installer.includes(value))
    throw new Error("Installer and approved release manifest disagree");
}
if (installer.length > 65536)
  throw new Error("Bootstrap script size cap exceeded");
const hash = createHash("sha256").update(installer).digest("hex");
writeFileSync(
  new URL("../public/install.sha256", import.meta.url),
  `${hash}  install.sh\n`,
);
console.log(`Verified installer policy and prepared SHA256: ${hash}`);
