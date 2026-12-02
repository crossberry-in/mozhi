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
    <section className="doc-section" aria-labelledby="distribution-heading">
      <span className="kicker">OFFICIAL RELEASE CATALOG</span>
      <h2 id="distribution-heading">Native archives. Explicit releases.</h2>
      <p role="status">{state}</p>
      <p>
        {stable
          ? `Latest published stable release: ${stable.version} · ${stable.release_date}`
          : "No stable release is currently listed. Experimental releases are labeled separately."}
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
