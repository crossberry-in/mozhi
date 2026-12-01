import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  ArrowUpRight,
  Check,
  GitBranch,
  Info,
  PackageCheck,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";
import { repository } from "@/lib/content";

export const metadata: Metadata = {
  title: "Release status",
  description:
    "Understand Mozhi’s current development version, earlier native publication, and published npm CLI before installing.",
};
export default function Releases() {
  return (
    <div className="container release-page">
      <div className="page-heading">
        <span className="kicker">
          <span />
          KNOW WHAT YOU’RE RUNNING
        </span>
        <h1>
          Progress, <span>without the guesswork.</span>
        </h1>
        <p>
          Source development and published binaries are different things.
          <br />
          Here’s the current picture.
        </p>
      </div>
      <div className="release-grid">
        <article className="release-card release-current">
          <div className="release-top">
            <span className="tag tag-green">CURRENT SOURCE DEVELOPMENT</span>
            <GitBranch size={21} />
          </div>
          <h2>
            3.12.0<span>experimental native</span>
          </h2>
          <p>
            The first Universal Build System phase adds verified MZX packages to
            the scalar native toolchain.
          </p>
          <ul>
            <li>
              <Check size={13} />
              Package 2.0 build / run / inspect / verify
            </li>
            <li>
              <Check size={13} />
              Legacy MIR 1.0 compatibility
            </li>
            <li>
              <Check size={13} />
              Direct <code>mz app.mzx</code> execution
            </li>
            <li>
              <Check size={13} />
              Existing host Linux standalone reuse
            </li>
          </ul>
          <div className="release-warning">
            <Info size={15} />
            No 3.12 runtime package has been published.
          </div>
          <Link href="/docs/#quick-start" className="button button-green">
            Build from source
            <ArrowRight size={15} />
          </Link>
        </article>
        <article className="release-card">
          <div className="release-top">
            <span className="tag">EARLIER NATIVE PUBLICATION</span>
            <PackageCheck size={21} />
          </div>
          <h2>
            3.11.0<span>experimental native</span>
          </h2>
          <p>
            The earlier NXC native scalar runtime was published after native
            x64/ARM64 validation for that revision.
          </p>
          <p>
            <code>admin/mozhi@3.11.0</code> remains an immutable artifact. It
            does not include the 3.12 package core or the new C++ migration. The
            installer is still 3.11-only.
          </p>
          <a
            href={`${repository}/blob/main/docs/MZ_INSTALLER_REPORT.md`}
            className="text-link"
          >
            Read the publication report
            <ArrowUpRight size={14} />
          </a>
        </article>
        <article className="release-card">
          <div className="release-top">
            <span className="tag">PUBLISHED NPM PROFILE</span>
            <PackageCheck size={21} />
          </div>
          <h2>
            3.10.0<span>full-language CLI</span>
          </h2>
          <p>
            The earlier published CLI provides the interpreter, web, package and
            app workflow with Node.js 22+.
          </p>
          <CodeBlock
            title="Pin the published CLI"
            code="npm install -g @crossberryweb/mozhi@3.10.0"
          />
          <p>
            Source changes do not automatically update the packaged binaries.
            Check your CLI version before using native 3.12 build flags.
          </p>
          <a
            href={`${repository}/blob/main/docs/releases/3.10.0.md`}
            className="text-link"
          >
            Read the publication record
            <ArrowUpRight size={14} />
          </a>
        </article>
      </div>
      <div className="release-evidence">
        <h2>Evidence over asterisks.</h2>
        <p>
          The package-core and C++ migration reports document test results and
          platform limitations. Local x86_64 success is not ARM64, Clang or
          cross-platform certification.
        </p>
        <div>
          <a href={`${repository}/blob/main/docs/UNIVERSAL_312_REPORT.md`}>
            3.12 package-core validation
            <ArrowUpRight size={15} />
          </a>
          <a href={`${repository}/blob/main/docs/CPP_MIGRATION.md`}>
            C++ migration validation
            <ArrowUpRight size={15} />
          </a>
        </div>
      </div>
    </div>
  );
}
