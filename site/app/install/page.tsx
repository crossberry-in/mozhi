import type { Metadata } from "next";
import Link from "next/link";
import { ArrowRight, ShieldCheck } from "lucide-react";
import { CodeBlock } from "@/components/ui";
import {
  installerSha256,
  release,
  verifiedInstallerCommand,
} from "@/lib/installation";

export const metadata: Metadata = {
  title: "Install Mozhi",
  description:
    "Install the verified official Mozhi interpreter on Ubuntu or Debian, Linux x86_64 and ARM64. Checksummed downloads, updates and safe removal.",
};

export default function Install() {
  return (
    <div className="container release-page">
      <div className="page-heading">
        <span className="kicker">
          <span />
          INSTALL MOZHI
        </span>
        <h1>
          A small download.
          <br />
          <span>A verified beginning.</span>
        </h1>
        <p>
          The official Linux installer. Your home directory. No Node.js
          required.
        </p>
      </div>
      <article className="docs-article legal-article install-article">
        <div className="callout">
          <ShieldCheck size={20} />
          <div>
            <strong>Published interpreter · {release.version}</strong>
            <p>
              Ubuntu / Debian · Linux x86_64 or ARM64 · no sudo during
              installation
            </p>
          </div>
        </div>
        <nav aria-label="Installation sections" className="install-sections">
          <a href="#linux">Linux</a>
          <a href="#verify">Verification</a>
          <a href="#manage">Update &amp; uninstall</a>
          <a href="#android">Android Linux</a>
          <a href="#troubleshooting">Troubleshooting</a>
        </nav>
        <section className="doc-section" id="linux">
          <h2>01 · Install on Ubuntu or Debian</h2>
          <p>
            Use a normal user account with a writable home directory. If needed,
            install the system prerequisites first (this is the only step that
            may need administrator access):
          </p>
          <CodeBlock
            title="System prerequisites"
            code="sudo apt-get update\nsudo apt-get install -y ca-certificates curl coreutils tar gzip"
          />
          <p>
            Copy this entire block. It downloads the installer to a temporary
            file, checks its exact SHA256, and only then runs it. Do not pipe a
            download directly into a shell.
          </p>
          <CodeBlock
            title="Install the verified interpreter"
            code={verifiedInstallerCommand("install")}
          />
          <p>
            The installer detects Linux and your CPU, downloads the official
            published package, checks the archive and selected executable, then
            runs a version check and a small Mozhi program before activation. It
            does not run package scripts or install npm.
          </p>
          <CodeBlock
            title="Use Mozhi in this terminal"
            code={
              'export PATH="$HOME/.local/bin:$PATH"\nhash -r\nmz --version\nprintf \'echo("Hello, Mozhi!")\\n\' > hello.mz\nmz hello.mz'
            }
          />
          <p>
            Expected version: <code>Mozhi {release.version}</code>. Installation
            creates <code>~/.local/bin/mz</code> pointing to a verified
            generation under <code>~/.local/share/mozhi-website/</code>.
            Original release terms are retained beside the executable.
          </p>
          <h3>Choose the right command profile</h3>
          <p>
            This installs the published interpreter executable, not the Node.js
            npm launcher. Launcher package/app management commands are not
            included. If you need that workflow, use the{" "}
            <Link href="/docs/#profiles">pinned npm CLI instructions</Link>{" "}
            instead; do not put two different <code>mz</code> commands in the
            same location. The native 3.12 scalar build/package/standalone
            commands in the documentation require that separate development
            runtime. This installer does not provide 3.12.
          </p>
        </section>
        <section className="doc-section" id="verify">
          <h2>02 · Know what you are running</h2>
          <p>
            The command above pins the installer hash from this page. A checksum
            downloaded alongside a script is not an independent trust anchor.
            Trust the official HTTPS website first; if verification fails, stop
            and refresh this page rather than bypassing the check. A stale
            cached page and newer installer may legitimately disagree.
          </p>
          <p>
            <a href="/install.sh" download>
              Download the installer for inspection
            </a>{" "}
            ·{" "}
            <a href="/install.sha256" download>
              Download its SHA256 record
            </a>
            . Read the script before running it. HTTPS and checksums protect
            transport/integrity, not against a compromised publisher or device.
          </p>
          <h3>Installer SHA256</h3>
          <p className="installer-hash">
            <code>{installerSha256}</code>
          </p>
          <h3>Approved official artifact</h3>
          <p>
            <a href={release.archive.url}>
              @crossberryweb/mozhi {release.version} package
            </a>{" "}
            ·{" "}
            <a href={release.archive.metadata}>official npm release metadata</a>
            . The fixed archive is{" "}
            {release.archive.size.toLocaleString("en-US")} bytes. This installer
            does not resolve an arbitrary “latest” URL or accept a custom
            download mirror.
          </p>
          <p className="installer-hash">
            <code>{release.archive.sha256}</code>
          </p>
          <h3>Selected executable SHA256</h3>
          <p className="installer-hash">
            Linux x86_64
            <br />
            <code>{release.targets.x86_64.sha256}</code>
          </p>
          <p className="installer-hash">
            Linux ARM64
            <br />
            <code>{release.targets.arm64.sha256}</code>
          </p>
          <p>
            Linux x86_64 installation and program execution were tested for this
            installer. The ARM64 artifact’s checksum and executable architecture
            were verified; ARM64 hardware execution and Android environments
            were not tested here. Other distributions may work with the listed
            tools but are not validated.
          </p>
        </section>
        <section className="doc-section" id="manage">
          <h2>03 · Update, check, or remove</h2>
          <p>
            <code>update</code> reinstalls the version approved by this website
            installer: currently {release.version}. It does not promise a newer
            release or upgrade to 3.12. Revisit this page and use its current
            verified command when updating. Existing generations are retained
            until uninstall; normal activation errors restore the previous
            executable link.
          </p>
          <CodeBlock
            title="Update the managed installation"
            code={verifiedInstallerCommand("update")}
          />
          <CodeBlock
            title="Check a managed installation"
            code={verifiedInstallerCommand("status")}
          />
          <CodeBlock
            title="Uninstall the managed installation"
            code={verifiedInstallerCommand("uninstall")}
          />
          <p>
            Removal needs no network access once you have a verified copy of the
            script: <code>sh install.sh uninstall</code>. It checks ownership
            receipts and checksums before removing managed binaries, the managed
            link, and exact installer PATH blocks. Your programs and unrelated
            shell settings remain. Small ownership/lock directories are
            retained; modified managed files or unrelated <code>mz</code>{" "}
            executables are never adopted or overwritten.
          </p>
          <h3>PATH and shell profiles</h3>
          <p>
            When your PATH needs it, the installer adds a marked block to your
            login profile and active Bash/Zsh profile. Open a new terminal or
            use the export command above. For Fish, custom shells, or centrally
            managed dotfiles, configure PATH yourself and run the verified
            script with <code>install --no-modify-path</code>. Symlinked,
            hardlinked, foreign-owned or group/world-writable profiles fail
            closed instead of being edited.
          </p>
        </section>
        <section className="doc-section" id="android">
          <h2>04 · Android through a Linux environment</h2>
          <p>
            Native Android/Termux is not a supported target. On a compatible
            64-bit Android device, use a Debian or Ubuntu userspace through
            Termux’s <code>proot-distro</code>. These are environment setup
            instructions, not a claim of device validation:
          </p>
          <CodeBlock
            title="In an existing trusted Termux installation"
            code="pkg update\npkg install proot-distro\nproot-distro install debian\nproot-distro login debian --shared-tmp"
          />
          <CodeBlock
            title="Inside Debian (root shell in the proot environment)"
            code="apt-get update\napt-get install -y ca-certificates curl coreutils tar gzip"
          />
          <p>
            Then use the Linux verified installation block above inside Debian.
            Install under the home directory of the Linux user you intend to
            use, not Termux’s Android home. If Android environment variables are
            inherited, confirm you are inside Debian/Ubuntu before running{" "}
            <code>unset ANDROID_ROOT ANDROID_DATA</code>. Do not unset them just
            to bypass the native Android rejection. Kernel restrictions,
            emulation and execution permissions can still prevent a verified
            binary from running; the installer will stop rather than activate
            it.
          </p>
        </section>
        <section className="doc-section" id="troubleshooting">
          <h2>05 · Clear errors. No silent overrides.</h2>
          <ul>
            <li>
              <strong>Unsupported platform:</strong> only Linux x86_64/amd64 and
              ARM64/aarch64 are selected. macOS, Windows, 32-bit ARM, RISC-V and
              native Android are rejected.
            </li>
            <li>
              <strong>Checksum, size or architecture mismatch:</strong> nothing
              downloaded is executed before all integrity checks pass. Stop; do
              not disable verification.
            </li>
            <li>
              <strong>Another mz exists:</strong> inspect{" "}
              <code>command -v mz</code>. Resolve the conflict yourself; the
              installer will not replace an unrelated command.
            </li>
            <li>
              <strong>Command not found:</strong> open a new terminal, export
              the PATH above, or try <code>~/.local/bin/mz --version</code>. An
              earlier PATH entry can shadow this installation; inspect{" "}
              <code>command -v mz</code>.
            </li>
            <li>
              <strong>Installer locked or interrupted:</strong> ensure no
              installer process is active before inspecting{" "}
              <code>~/.local/share/mozhi-website/.lock</code>. Do not blindly
              delete markers or ownership receipts. Power-loss recovery is not
              guaranteed.
            </li>
            <li>
              <strong>Permission or profile error:</strong> do not rerun with
              sudo. Fix your user-owned directory permissions or use an
              appropriate home directory. Managed profiles must not be
              redirected or writable by other users.
            </li>
          </ul>
        </section>
        <div className="doc-bottom">
          <span>Installed. Verified. Ready for a first line.</span>
          <Link href="/docs/">
            Read the documentation <ArrowRight size={13} />
          </Link>
        </div>
      </article>
    </div>
  );
}
