"use client";

import { useEffect, useState } from "react";
import { CodeBlock } from "@/components/ui";

type AptStatus = {
  available: boolean;
  version?: string;
  fingerprint?: string;
  valid_until?: string;
  architectures?: string[];
  packages?: {
    architecture: string;
    version: string;
    size: number;
    sha256: string;
    url: string;
  }[];
};
const setup = `curl -fsSL https://cbmz.netlify.app/apt/key.gpg \\
  | sudo gpg --dearmor -o /usr/share/keyrings/mozhi.gpg

echo "deb [arch=arm64,amd64 signed-by=/usr/share/keyrings/mozhi.gpg] https://cbmz.netlify.app/apt stable main" \\
  | sudo tee /etc/apt/sources.list.d/mozhi.list

sudo apt update
sudo apt install mozhi

mozhi --version
mz --version`;
export function AptDistribution() {
  const [status, setStatus] = useState<AptStatus | null>(null);
  useEffect(() => {
    const controller = new AbortController();
    fetch("/api/apt/status", { cache: "no-store", signal: controller.signal })
      .then(async (response) => {
        const data = await response.json();
        if (!controller.signal.aborted)
          setStatus(
            response.ok && data.available ? data : { available: false },
          );
      })
      .catch(() => {
        if (!controller.signal.aborted) setStatus({ available: false });
      });
    return () => controller.abort();
  }, []);
  return (
    <section className="doc-section" id="apt" aria-labelledby="apt-heading">
      <span className="kicker">UBUNTU &amp; DEBIAN</span>
      <h2 id="apt-heading">Official APT repository</h2>
      <p role="status">
        {status === null
          ? "Checking signed repository availability…"
          : status.available
            ? `Latest signed stable package: Mozhi ${status.version}`
            : "APT is not currently verified as available. Do not add this source until a signed stable snapshot and its official fingerprint are published. Existing installation methods remain available below."}
      </p>
      <p>
        Packages target Ubuntu 22.04 or newer and Debian 12 or newer, with GNU
        libc 2.34+ on ARM64 (arm64/aarch64) and AMD64 (amd64/x86_64). Only
        architectures listed in a published signed snapshot are available. An
        experimental runtime is not automatically a stable APT release.
      </p>
      <p>
        Before first use, independently confirm the official signing
        fingerprint. The key URL contains an ASCII-armored public key for the
        dearmor command. APT verifies SHA256-signed repository metadata, its
        expiry, and package hashes; never use trusted=yes or bypass signature
        errors.
      </p>
      {status?.available && status.fingerprint && (
        <p>
          Current signing fingerprint: <code>{status.fingerprint}</code>.
          Metadata valid until <time>{status.valid_until}</time>.
        </p>
      )}
      <h3>1 · Prepare your system</h3>
      <CodeBlock
        title="APT prerequisites · supported Linux systems only"
        code={`dpkg --print-architecture
sudo apt update
sudo apt install ca-certificates curl gnupg`}
      />
      <p>
        Continue only if your architecture is listed in the active snapshot and
        you have independently confirmed the signing fingerprint above.
      </p>
      <h3>2 · Add the signed repository and install</h3>
      <CodeBlock
        title="Ubuntu / Debian · use only after repository activation"
        code={setup}
      />
      <h3>3 · Update or uninstall</h3>
      <CodeBlock
        title="Update and uninstall"
        code={`sudo apt update\nsudo apt upgrade mozhi\n\n# Remove only the APT-managed package\nsudo apt remove mozhi`}
      />
      <p>
        APT manages /usr/bin/mozhi and /usr/bin/mz. It does not migrate or
        delete home-managed installations, edit your shell profile, or remove
        user projects. Check command -v mz and command -v mozhi: a home or
        /usr/local command can shadow the package. Back up unmanaged files
        already at the package paths before installation. Do not use
        force-overwrite to resolve a conflict with another package.
      </p>
      {status?.available &&
        status.packages?.map((pkg) => (
          <div key={`${pkg.version}-${pkg.architecture}`}>
            <a
              href={`/apt/pool/main/mozhi_${pkg.version}_${pkg.architecture}.deb`}
              download
            >
              mozhi_{pkg.version}_{pkg.architecture}.deb ·{" "}
              {pkg.size.toLocaleString("en-US")} bytes
            </a>
            <CodeBlock
              title={`SHA256 · ${pkg.architecture}`}
              code={pkg.sha256}
            />
          </div>
        ))}
    </section>
  );
}
