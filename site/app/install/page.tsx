import { AptDistribution } from "@/components/apt-distribution";
import { ReleaseDistribution } from "@/components/release-distribution";
import type { Metadata } from "next";
import Link from "next/link";
import { ArrowRight, ShieldCheck } from "lucide-react";
import { CodeBlock } from "@/components/ui";
import { release, verifiedInstallerCommand } from "@/lib/installation";

export const metadata: Metadata = {
  title: "Install Mozhi",
  description:
    "Official compiled Mozhi installer for Linux x86_64 and ARM64. Verified native 3.12.0 downloads, home-only installation, updates and safe removal.",
  alternates: { canonical: "https://cbmz.netlify.app/install" },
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
          A native beginning.
          <br />
          <span>Verified, byte by byte.</span>
        </h1>
        <p>
          One official installation page. Compiled installers. No runtime
          toolchain required.
        </p>
      </div>
      <article className="docs-article legal-article install-article">
        <div className="callout">
          <ShieldCheck size={20} />
          <div>
            <strong>Mozhi {release.version} · experimental native</strong>
            <p>
              Linux x86_64 / ARM64 · Ubuntu / Debian · user-local installation
            </p>
          </div>
        </div>
        <nav aria-label="Installation sections" className="install-sections">
          <a href="#published-install">Quick start · Linux</a>
          <a href="#apt">APT · Ubuntu / Debian</a>
          <a href="#linux">Pinned binary alternative</a>
          <a href="#downloads">Binary downloads</a>
          <a href="#manage">Update &amp; uninstall</a>
          <a href="#platforms">Platforms &amp; testing</a>
        </nav>
        <section
          className="doc-section"
          aria-labelledby="choose-install-heading"
        >
          <h2 id="choose-install-heading">Choose your installation method</h2>
          <p>
            New to Mozhi? Follow the{" "}
            <a href="#published-install">Linux quick start</a> to install a
            published native release as your normal user. Check its stable or
            experimental label before installing. You do not need Node.js, npm,
            Python or a compiler.
          </p>
          <p>
            Prefer system packages? The{" "}
            <a href="#apt">Ubuntu / Debian APT instructions</a> are below. Use
            them only when that section reports an available signed stable
            repository. Do not mix installation methods without checking which{" "}
            <code>mz</code> command is on PATH.
          </p>
        </section>
        <ReleaseDistribution />
        <AptDistribution />
        <section className="doc-section" id="linux">
          <h2>01 · Install the native toolchain</h2>
          <p>
            This is the published{" "}
            <strong>3.12.0 experimental native scalar/package-core</strong>{" "}
            release: scalar programs, native JIT, verified MZX packages and
            host-specific standalone builds. It is not the broader npm
            interpreter/launcher, and does not implement foreign-language
            adapters, general imports, WASM or a complete universal build
            system. <Link href="/docs/#profiles">Compare command profiles</Link>{" "}
            before replacing an existing installation.
          </p>
          <p>
            The command detects Linux and your CPU, downloads the matching
            compiled installer, verifies its pinned SHA256, then executes it.
            The installer independently detects its native OS/CPU and downloads
            only the matching official runtime archive. No downloaded shell
            script, npm, Node.js, Python, Go compiler or build tools are used.
          </p>
          <CodeBlock
            title="Install the verified binary"
            code={verifiedInstallerCommand("install")}
          />
          <p>
            Run as your normal Linux user, without sudo. You need HTTPS CA
            certificates, curl and coreutils for this copyable command; the
            compiled installer itself only needs system CA roots. The native
            runtime needs GNU libc and permission to execute JIT code. On
            Ubuntu/Debian, install missing prerequisites with your system
            package manager.
          </p>
          <CodeBlock
            title="Use Mozhi in this terminal"
            code={
              'export PATH="$HOME/.local/bin:$PATH"\nhash -r\nmz --version\nprintf \'echo("Hello, Mozhi!")\\n\' > hello.mz\nmz run hello.mz'
            }
          />
          <p>
            Expected: <code>Mozhi 3.12.0 (experimental native)</code>. The
            installer creates <code>~/.local/bin/mz</code> linked to a managed
            generation under <code>~/.local/share/mozhi-native/</code>. No
            system directories or shell profiles are edited. Add the PATH export
            above to your own shell configuration if needed. An earlier PATH
            entry can shadow this installation; check <code>command -v mz</code>
            .
          </p>
        </section>
        <section className="doc-section" id="downloads">
          <h2>02 · Compiled downloads. Explicit integrity.</h2>
          <p>
            Prefer a direct download? Choose your Linux architecture below.
            These links deliver native ELF executables—not scripts or installer
            source. Save as <code>mz-installer</code>, compare its SHA256 with
            this page before granting execution permission, then run{" "}
            <code>./mz-installer install</code>. Keep the verified executable if
            you want offline status or removal later.
          </p>
          {Object.entries(release.installers).map(([target, item]) => (
            <div key={target} className="doc-section">
              <h3>
                {target === "linux-aarch64"
                  ? "Linux ARM64 / aarch64"
                  : "Linux x86_64 / amd64"}
              </h3>
              <p>
                <a href={item.path} download="mz-installer">
                  Download compiled installer
                </a>{" "}
                · {item.size.toLocaleString("en-US")} bytes · installer{" "}
                {release.installerVersion}
              </p>
              <p className="installer-hash">
                <code>{item.sha256}</code>
              </p>
            </div>
          ))}
          <p>
            The compiled installer contains fixed official release URLs and
            archive SHA256 pins. It checks the complete archive before parsing
            it, then checks manifest member hashes and ELF architecture before
            running a version check and an actual program. A staged runtime is
            first verified as a raw executable in a private temporary directory,
            before any native store ownership metadata is created. The installed
            candidate and its dispatcher are checked again before either active
            symlink is changed.
          </p>
          <p>
            Trust this official HTTPS page before trusting its hashes. Checksums
            detect changed bytes, not a compromised publisher or device. There
            is no signature or sandbox certification claim. If a cached page and
            newer binary disagree, stop and refresh; never bypass verification.
          </p>
          <p>
            <a href="/install/SHA256SUMS" download="SHA256SUMS">
              Download installer SHA256SUMS
            </a>{" "}
            (for the two original architecture filenames).
          </p>
          <h3>Verification failures are never bypassed</h3>
          <p>
            The expected runtime version comes from the pinned release manifest.
            The current runtime prints{" "}
            <code>Mozhi 3.12.0 (experimental native)</code>. Standard Mozhi
            version forms are parsed strictly; a different version, empty
            output, invalid ELF or failed command is rejected. On failure, the
            installer prints expected and actual versions, quoted stdout and
            stderr, and the execution error, including loader or permission
            errors.
          </p>
          <p>
            Ordinary failures and cancellation remove incomplete temporary files
            and release locks. Verification failures do not create an installed
            release or change the legacy command. A pending recovery journal is
            reported as interrupted, not installed; retry with the verified
            installer rather than deleting old releases or disabling checks.
          </p>
          <h3>Runtime archive SHA256</h3>
          {Object.entries(release.targets).map(([target, item]) => (
            <p key={target} className="installer-hash">
              {target}
              <br />
              <code>{item.sha256}</code>
            </p>
          ))}
          <p>
            The original release terms and required runtime notices are
            installed beside the runtime. Earlier releases keep their own terms;
            the website ownership notice does not replace them.
          </p>
        </section>
        <section className="doc-section" id="manage">
          <h2>03 · Update, check, or remove</h2>
          <p>
            <code>update</code> installs the approved {release.version} runtime
            or retains an already-current verified installation without
            replacing links or creating duplicate releases. It does not resolve
            arbitrary “latest” downloads or migrate unrelated installations.
            Return to this page for a new verified installer when another
            version is approved.
          </p>
          <h3>Migrate an old website installation</h3>
          <p>
            Installer {release.installerVersion} recognizes both the old website
            and native layouts.
            <code>install</code> and <code>update</code> safely migrate a
            verified old website installation; <code>migrate</code> makes that
            intent explicit and is a no-op once the native installation is
            verified. The old binary, receipt, license, release directories and
            shell PATH blocks are retained. No uninstall or manual deletion is
            needed first.
          </p>
          <p>
            <strong>Profile warning:</strong> this switches the active command
            from the broader 3.10 interpreter to the narrower experimental 3.12
            native toolchain. It does not add old interpreter features to 3.12.
            The original binary remains at its old release path for independent
            use.
          </p>
          <CodeBlock
            title="Migrate a verified legacy installation"
            code={verifiedInstallerCommand("migrate")}
          />
          <p>
            The new release is staged and execution-verified before one atomic
            symlink replacement switches <code>~/.local/bin/mz</code>. Both
            verification passes leave the old active link unchanged on failure;
            neither an unrelated symlink nor the old binary is removed. Legacy
            installer directory locks and the new recovery journal protect the
            transition.
          </p>
          <h3>Check the installed format</h3>
          <p>
            Status reports installation state, release version, architecture,
            binary location, ownership, integrity, runtime verification and
            approved update availability separately. An empty releases directory
            or ownership marker alone is never reported as an installed runtime.
            Legacy status verifies SHA256 without executing the old program.
            Original native installer layouts are recognized and can be
            upgraded.
          </p>
          <CodeBlock
            title="Convenient updates after migration"
            code="mz update"
          />
          <p>
            The installed compiled dispatcher handles only this updater command;
            normal program/build/help arguments go directly to the unchanged
            native executable after receipt checks. Existing 0.2 installations
            need one update with the verified installer below to gain this
            convenience.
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
            A saved verified installer also supports{" "}
            <code>./mz-installer status</code> and{" "}
            <code>./mz-installer uninstall</code> without network access.
            Uninstall validates receipts and installed checksums before removing
            managed files and the exact managed link. Your programs, shell
            settings and unrelated executables are preserved. Small ownership
            and lock files remain to prevent unsafe adoption of the store.
          </p>
          <p>
            Unrelated <code>mz</code> files and symlinks are never overwritten.
            The old website format is recognized only when its
            <code>mozhi-website-installer-v1</code> marker, original 3.10.0
            receipt, CPU and pinned binary/terms checksums all match. Modified
            managed files, redirected directories, unsafe permissions and
            unknown receipts fail closed.
          </p>
          <p>
            Staging, a per-store file lock, atomic activation and a recovery
            journal protect ordinary updates. Failed activation attempts restore
            the previous executable. Power-loss behavior and hostile same-user
            processes are not exhaustively certified; inspect unexpected
            ownership or recovery errors rather than deleting user data.
          </p>
        </section>
        <section className="doc-section" id="platforms">
          <h2>04 · Platforms and actual tests</h2>
          <p>
            Linux x86_64 and ARM64 runtime conformance, installer
            integrity/ownership/rollback checks, and actual install → program
            execution → update → status → uninstall are exercised on separate
            native Ubuntu 24.04 runners before publication—not counted from a
            cross-build or emulator. The runtime requires GNU libc 2.34 or newer
            on both targets (for example, Ubuntu 22.04+ or Debian 12+). Other
            userspaces have not been distribution-certified.
          </p>
          <p>
            macOS, Windows, 32-bit Linux and native Android/Termux are
            unsupported. Android users may try a compatible Debian/Ubuntu
            userspace through a trusted proot environment, but this is not
            device validation. The inherited Android environment is rejected; do
            not bypass that rejection in native Termux. Kernel, libc and JIT
            restrictions can still prevent execution.
          </p>
          <ul>
            <li>
              <strong>Checksum or architecture mismatch:</strong> nothing
              downloaded is run before integrity checks pass. Stop; do not
              disable checks.
            </li>
            <li>
              <strong>Permission or path conflict:</strong> do not rerun with
              sudo. Inspect your home directory and the existing <code>mz</code>{" "}
              command.
            </li>
            <li>
              <strong>Runtime cannot execute:</strong> check your Linux CPU, GNU
              libc, execution permissions and JIT policy.
            </li>
            <li>
              <strong>Locked or interrupted operation:</strong> ensure no
              installer is running; retain the journal/receipts for diagnosis.
              Never blindly remove lock or ownership files.
            </li>
          </ul>
        </section>
        <div className="doc-bottom">
          <span>Native binaries. A verified first line.</span>
          <Link href="/docs/">
            Read the documentation <ArrowRight size={13} />
          </Link>
        </div>
      </article>
    </div>
  );
}
