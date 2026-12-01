// Server/build-time only. The bootstrap hash comes from the exact shipped script.
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import release from "./install-release.json";

export const installerUrl = "https://cbmz.netlify.app/install.sh";
export const installerSha256 = createHash("sha256")
  .update(readFileSync(join(process.cwd(), "public/install.sh")))
  .digest("hex");
export { release };

export function verifiedInstallerCommand(
  action: "install" | "update" | "uninstall" | "status",
) {
  return `(
  set -eu
  work=$(mktemp -d)
  trap 'rm -rf "$work"' EXIT HUP INT TERM
  curl -q --proto '=https' --tlsv1.2 --fail --silent --show-error --connect-timeout 15 --max-time 60 --max-filesize 65536 ${installerUrl} -o "$work/install.sh"
  printf '%s  %s\\n' '${installerSha256}' "$work/install.sh" | sha256sum -c -
  sh "$work/install.sh" ${action}
)`;
}
