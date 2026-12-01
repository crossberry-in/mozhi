import { ReleaseDistribution } from "@/components/release-distribution";
import type { Metadata } from "next";
import Link from "next/link";
import { ArrowRight, Check, GitBranch, Info, PackageCheck } from "lucide-react";
import { CodeBlock } from "@/components/ui";

export const metadata: Metadata = {
  title: "Release status",
  description:
    "Understand Mozhi’s current experimental native release, earlier native publication, and published npm CLI before installing.",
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
          Development features and published binaries are different things.
          <br />
          Here’s the current picture.
        </p>
      </div>
      <ReleaseDistribution />
      <div className="release-grid">
        <article className="release-card release-current">
          <div className="release-top">
            <span className="tag tag-green">PUBLISHED EXPERIMENTAL NATIVE</span>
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
            Linux x86_64 and ARM64 binaries; experimental scalar/package-core
            only.
          </div>
          <Link href="/install" className="button button-green">
            Install the native binary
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
            earlier NXC installer is still 3.11-only. The website binary
            installer serves 3.12.
          </p>
          <Link href="/docs/#profiles" className="text-link">
            Compare the native profiles
            <ArrowRight size={14} />
          </Link>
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
            Development updates do not automatically change packaged binaries.
            Check your CLI version before using native 3.12 build flags.
          </p>
          <Link href="/install" className="text-link">
            Compare with the native binary installer
            <ArrowRight size={14} />
          </Link>
        </article>
      </div>
      <div className="release-evidence" id="validation">
        <h2>Evidence over asterisks.</h2>
        <p>
          Package-core validation on native Linux x86_64 recorded 52 passing
          Rust tests (one existing ignored), 19 package/CLI tests and 26
          integration tests. The C++17 interpreter migration passed its local
          regression and sanitizer checks. The separate 3.12 release gates run
          the runtime and compiled installer on native Linux x86_64 and ARM64.
          This is not general cross-platform certification. Use only the
          features supported by your installed profile.
        </p>
        <div>
          <Link href="/docs/#packages">
            MZX compatibility and verification
            <ArrowRight size={15} />
          </Link>
          <Link href="/docs/#compiler">
            Compiler and interpreter profiles
            <ArrowRight size={15} />
          </Link>
        </div>
      </div>
    </div>
  );
}
