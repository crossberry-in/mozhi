import release from "./install-release.json";

export { release };
export const installationUrl = "https://cbmozhi.netlify.app/install";

export function verifiedInstallerCommand(
  action: "install" | "update" | "uninstall" | "status" | "migrate",
) {
  const x64 = release.installers["linux-x86_64"];
  const arm = release.installers["linux-aarch64"];
  return `(
  set -eu
  case "$(uname -s)/$(uname -m)" in
    Linux/x86_64|Linux/amd64) file='${x64.path}'; sha='${x64.sha256}' ;;
    Linux/aarch64|Linux/arm64) file='${arm.path}'; sha='${arm.sha256}' ;;
    *) printf '%s\\n' 'Unsupported platform: Linux x86_64 or ARM64 required.' >&2; exit 1 ;;
  esac
  work=$(mktemp -d)
  trap 'rm -rf "$work"' EXIT HUP INT TERM
  curl -q --proto '=https' --tlsv1.2 --fail --silent --show-error --connect-timeout 15 --max-time 120 --max-filesize 16777216 "https://cbmozhi.netlify.app$file" -o "$work/mz-installer"
  printf '%s  %s\\n' "$sha" "$work/mz-installer" | sha256sum -c -
  chmod 700 "$work/mz-installer"
  "$work/mz-installer" ${action}
)`;
}
