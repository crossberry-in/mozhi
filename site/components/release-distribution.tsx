"use client";

import { useEffect, useState } from "react";
import { CodeBlock } from "@/components/ui";

type Release = {
  version: string;
  release_date: string;
  channel: "stable" | "experimental";
  release_notes: string;
  publication_timestamp: string;
  files: Record<
    string,
    {
      filename: string;
      sha256: string;
      size: number;
      url: string;
      format?: string;
    }
  >;
};
export function ReleaseDistribution() {
  const [releases, setReleases] = useState<Release[]>([]);
  const [latest, setLatest] = useState<string | null>(null);
  const [state, setState] = useState("Loading published release catalog…");
  useEffect(() => {
    const abort = new AbortController();
    Promise.all([
      fetch("/api/releases", { signal: abort.signal, cache: "no-store" }),
      fetch("/api/releases/latest", {
        signal: abort.signal,
        cache: "no-store",
      }),
    ])
      .then(async ([all, current]) => {
        if (!all.ok) throw new Error("unavailable");
        const data = await all.json();
        if (!Array.isArray(data.releases)) throw new Error("invalid catalog");
        setReleases(data.releases);
        if (current.ok) setLatest((await current.json()).version);
        setState(
          data.releases.length
            ? "Published catalog loaded."
            : "No release has been manually published to this catalog yet.",
        );
      })
      .catch(() => {
        if (!abort.signal.aborted)
          setState(
            "Release service unavailable. Existing verified downloads below remain available; no latest version is assumed.",
          );
      });
    return () => abort.abort();
  }, []);
  const stable =
    releases.find(
      (release) => release.version === latest && release.channel === "stable",
    ) ?? releases.find((release) => release.channel === "stable");
  return (
    <section
      className="doc-section"
      id="published-install"
      aria-labelledby="distribution-heading"
    >
      <span className="kicker">OFFICIAL RELEASE CATALOG</span>
      <h2 id="distribution-heading">Linux quick start</h2>
      <p role="status">{state}</p>
      <p>
        {stable
          ? `Latest published stable release: ${stable.version} · ${stable.release_date}`
          : "No stable release is currently listed. Experimental releases are labeled separately."}
      </p>
      <h3>1 · Check your platform and prerequisites</h3>
      <p>
        Open a terminal on Linux ARM64 (aarch64) or AMD64 (x86_64), with GNU
        libc 2.34 or newer. On Ubuntu / Debian, install missing prerequisites:
      </p>
      <CodeBlock
        title="Ubuntu / Debian prerequisites"
        code={`uname -srm
sudo apt update
sudo apt install ca-certificates curl coreutils tar gzip util-linux`}
      />
      <h3>2 · Install Mozhi as your normal user</h3>
      <p>
        Do not run the installer with sudo. Review the linked{" "}
        <a href="/install.sh">official installer</a> before executing it. If the
        published catalog is unavailable or has no latest release, the command
        stops; do not bypass verification errors.
      </p>
      <CodeBlock
        title="Install a manually published release"
        code="curl -fsSL https://cbmz.netlify.app/install.sh | sh"
      />
      <p>
        This downloads the one official shell installer. Review it before piping
        it to your shell. It never downloads another script, verifies the
        selected .tar.gz archive before extraction and its native executable
        before execution, and refuses to replace unrelated or legacy commands.
        Prerequisites include curl, GNU coreutils, tar, gzip, flock and GNU libc
        2.34+. No published latest release means installation stops without
        changing Mozhi.
      </p>
      <h3>3 · Set PATH and run your first program</h3>
      <CodeBlock
        title="Verify and run Mozhi"
        code={`export PATH="$HOME/.local/bin:$PATH"
hash -r
command -v mz
mz --version
printf 'echo("Hello, Mozhi!")\\n' > hello.mz
mz run hello.mz`}
      />
      <p>
        Expected program output: <code>Hello, Mozhi!</code>. Check that the
        version matches the published release you installed. To keep the command
        available in new terminals, add the PATH export to your shell
        configuration (for example <code>~/.bashrc</code> for Bash), then reopen
        your terminal. The installer does not edit your shell configuration. If
        a different installation appears, inspect <code>command -v mz</code>{" "}
        before changing or removing anything.
      </p>
      <p>
        Already using a different installer? See the{" "}
        <a href="#manage">update and uninstall instructions</a> for that method;
        do not delete another installation&apos;s files or use APT commands to
        manage a home-installed runtime.
      </p>
      <h3>Published release downloads</h3>
      {releases.map((release) => (
        <article className="release-card" key={release.version}>
          <h3>
            {release.version}{" "}
            {latest === release.version
              ? "· Latest published"
              : "· Previous release"}
          </h3>
          <p>
            {release.channel === "stable"
              ? "Stable"
              : "Experimental — not a stable release"}{" "}
            · {release.release_date}
          </p>
          <p style={{ whiteSpace: "pre-wrap" }}>{release.release_notes}</p>
          {Object.entries(release.files)
            .filter(([, file]) => file.format === "tar.gz")
            .map(([arch, file]) => (
              <div key={arch}>
                <a
                  href={`/${release.version}/${arch}.tar.gz`}
                  download={file.filename}
                >
                  {arch}.tar.gz · {file.size.toLocaleString("en-US")} bytes
                </a>
                <p className="installer-hash">
                  <code>{file.sha256}</code>
                </p>
                <CodeBlock
                  title={`SHA256 · ${release.version} · ${arch}`}
                  code={file.sha256}
                />
              </div>
            ))}
        </article>
      ))}
      <p>
        No database credentials, upload keys or storage object identifiers are
        sent to this component. Upload and publish are separate, explicitly
        requested agent operations; these public APIs are keyless.
      </p>
    </section>
  );
}
