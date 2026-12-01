import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  ArrowUpRight,
  BookOpen,
  ChevronRight,
  CircleHelp,
  Code2,
  Info,
  Package,
  Terminal,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";
import { repository } from "@/lib/content";

export const metadata: Metadata = {
  title: "Documentation",
  description:
    "Get started with Mozhi. Choose your CLI, learn scalar syntax, and build and verify MZX packages.",
};
const sections = [
  {
    label: "GETTING STARTED",
    links: [
      { id: "quick-start", name: "Quick start" },
      { id: "profiles", name: "Choose your CLI" },
    ],
  },
  {
    label: "THE LANGUAGE",
    links: [
      { id: "language", name: "Language basics" },
      { id: "stdin", name: "Terminal input" },
    ],
  },
  {
    label: "BUILD & DISTRIBUTE",
    links: [
      { id: "packages", name: "MZX packages" },
      { id: "standalone", name: "Standalone executables" },
      { id: "next", name: "Where to go next" },
    ],
  },
];

export default function Docs() {
  return (
    <div className="container docs-layout">
      <aside className="docs-sidebar">
        <Link href="/docs/" className="sidebar-title">
          <BookOpen size={17} />
          Documentation
        </Link>
        {sections.map((section) => (
          <div className="sidebar-group" key={section.label}>
            <span>{section.label}</span>
            {section.links.map((link) => (
              <a href={`#${link.id}`} key={link.id}>
                {link.name}
              </a>
            ))}
          </div>
        ))}
        <a className="sidebar-source" href={`${repository}/tree/main/docs`}>
          Full source manual
          <ArrowUpRight size={13} />
        </a>
        <div className="sidebar-tip">
          <CircleHelp size={17} />
          <strong>A little help, offline.</strong>
          <p>
            Run <code>mz help universal</code> with the native 3.12 CLI.
          </p>
        </div>
      </aside>
      <article className="docs-article">
        <div className="breadcrumbs">
          <BookOpen size={12} />
          <span>Documentation</span>
          <ChevronRight size={12} />
          <span>Getting started</span>
        </div>
        <header className="doc-intro">
          <span className="kicker">
            <span />
            START SOMETHING SMALL
          </span>
          <h1>Hello, Mozhi.</h1>
          <p>
            Your first program is a few lines away. Let’s get the right
            toolchain in place, write something simple, and see what happens.
          </p>
        </header>
        <div className="callout">
          <Info size={18} />
          <div>
            <strong>Two profiles. Different possibilities.</strong>
            <p>
              This guide uses the <b>3.12 experimental native scalar CLI</b>.
              The published npm 3.10 CLI supports the broader interpreter
              language, but has different build commands. Always check{" "}
              <code>mz --version</code>.
            </p>
          </div>
        </div>
        <section id="quick-start" className="doc-section">
          <h2>
            <span>01</span>Your first five minutes
          </h2>
          <p>
            The 3.12 native development CLI is built from source. You’ll need a
            Rust toolchain and host linker on Linux. Local validation is x86_64;
            the existing native architecture also targets AArch64, but the
            newest changes are not verified there yet.
          </p>
          <CodeBlock
            title="Build from source"
            code={`git clone ${repository}.git\ncd mozhi\ncargo build --offline --locked --release -p mozhi -p mozhi-engine\n./target/release/mz --version`}
          />
          <p>
            Use <code>./target/release/mz</code> below, or add its directory to
            your <code>PATH</code>. Building it does not update another
            installed CLI.
          </p>
          <h3>Write your first program</h3>
          <p>
            Create a file called <code>hello.mz</code>:
          </p>
          <CodeBlock
            title="hello.mz"
            language="mozhi"
            code={
              'echo("Hello, world!")\n\nfn add(a, b) {\n    return a + b\n}\necho(add(20, 22))'
            }
          />
          <CodeBlock title="Run your source" code="mz run hello.mz" />
          <div className="expected-output">
            <span>
              <Terminal size={13} />
              Expected output
            </span>
            <pre>{"Hello, world!\n42"}</pre>
          </div>
        </section>
        <section id="profiles" className="doc-section">
          <h2>
            <span>02</span>Choose your CLI
          </h2>
          <p>
            Mozhi’s tools share familiar names. Their supported features are not
            interchangeable.
          </p>
          <div className="profile-list">
            <div>
              <span className="tag tag-green">SOURCE DEVELOPMENT</span>
              <h3>Native 3.12.0</h3>
              <p>
                Scalar syntax, Rust native JIT, stdin, MIR and the new MZX
                package core. No published 3.12 package. No imports, web APIs or
                foreign adapters in this profile.
              </p>
            </div>
            <div>
              <span className="tag">EARLIER NATIVE PUBLICATION</span>
              <h3>Native 3.11.0</h3>
              <p>
                The NXC runtime <code>admin/mozhi@3.11.0</code> supports the
                earlier scalar toolchain. It cannot read new package 2.0
                containers. The installer remains 3.11-only.
              </p>
            </div>
            <div>
              <span className="tag">PUBLISHED NPM CLI</span>
              <h3>npm 3.10.0</h3>
              <p>
                Full-language interpreter, web, packages and apps. Requires
                Node.js 22+. Its C-based native-build subset is a different
                pipeline.
              </p>
              <CodeBlock
                title="Install the pinned npm CLI"
                code="npm install -g @crossberryweb/mozhi@3.10.0"
              />
            </div>
          </div>
          <p>
            The interpreter sources in this repository have migrated to C++17.
            Its source version remains 3.10.0; this does not imply a new
            published npm binary.
          </p>
        </section>
        <section id="language" className="doc-section">
          <h2>
            <span>03</span>Simple, on purpose
          </h2>
          <p>
            Use <code>let</code> for mutable values, <code>const</code> for
            constants, and explicit <code>return</code> in numeric functions.
            Output calls take one argument in the native scalar profile.
          </p>
          <CodeBlock
            title="basics.mz"
            language="mozhi"
            code={
              "const limit = 3\nlet count = 1\nwhile (count <= limit) {\n    echo(count)\n    count += 1\n}"
            }
          />
          <p>
            These scalar examples do not imply support for arrays, objects,
            closures, string concatenation, imports, shell calls or web APIs in
            the native CLI. For the broader interpreter language, follow the
            version-scoped repository guides.
          </p>
          <Link className="text-link" href="/playground/">
            Explore more examples
            <ArrowRight size={15} />
          </Link>
        </section>
        <section id="stdin" className="doc-section">
          <h2>
            <span>04</span>Meet your terminal
          </h2>
          <p>
            Pipes, redirection and heredocs go through the native compiler
            pipeline without creating a temporary source file. Native source
            input is bounded to 1 MiB.
          </p>
          <CodeBlock
            title="A quick idea, no file required"
            code={
              "mz - <<'MZ'\necho(\"Hello from the terminal\")\nlet value = 100\necho(value * 2)\nMZ\n\ncat hello.mz | mz run -"
            }
          />
          <p>
            Use <code>mz check -</code> for checking, or{" "}
            <code>mz build - --format mzx -o app.mzx</code> to package stdin.
            Existing depth, fuel, output and compiler bounds still apply.
          </p>
        </section>
        <section id="packages" className="doc-section">
          <h2>
            <span>05</span>A package you can inspect
          </h2>
          <p>
            In native 3.12, opt into the custom MZX package 2.0 container. It
            includes a bounded manifest, one scalar MIR artifact, and
            whole-package and payload SHA256 checks.
          </p>
          <CodeBlock
            title="Package, inspect, verify, run"
            code={
              "mz build hello.mz --format mzx --mode portable -o hello.mzx\nmz inspect hello.mzx\nmz verify hello.mzx\nmz hello.mzx"
            }
          />
          <div className="callout callout-warm">
            <Info size={18} />
            <div>
              <strong>Portable representation ≠ universal execution</strong>
              <p>
                “Portable” means architecture-independent scalar MIR data, not
                WASM or execution on every OS. A matching native runtime is
                still required. Checksums prove integrity, not the author’s
                trustworthiness.
              </p>
            </div>
          </div>
          <p>
            Default <code>mz build hello.mz</code> still emits legacy MIR 1.0.
            Both formats use the <code>.mzx</code> extension, and 3.12 reads
            both. These are not ZIP archives, and <code>chmod +x</code> does not
            convert MIR into an executable.
          </p>
          <a
            className="text-link"
            href={`${repository}/blob/main/docs/UNIVERSAL_312_FORMAT.md`}
          >
            Read the exact format specification
            <ArrowUpRight size={15} />
          </a>
        </section>
        <section id="standalone" className="doc-section">
          <h2>
            <span>06</span>Take it with you
          </h2>
          <p>
            Create a target-specific host Linux ELF with the existing embedded
            lazy JIT. It is not AOT or a universal binary.
          </p>
          <CodeBlock
            title="Build a host executable"
            code={
              "mz build hello.mzx --format bin --mode native -o hello\n./hello\nmz inspect hello\nmz verify hello"
            }
          />
          <p>
            It runs without the original source, an installed Mozhi CLI or a
            development compiler. It still needs normal Linux loader/system
            libraries and permission to JIT. Inspection verifies its marked
            container and embedded MIR, not every native byte or dynamic
            dependency.
          </p>
        </section>
        <section id="next" className="doc-section">
          <h2>Keep exploring.</h2>
          <div className="doc-next-links">
            <Link href="/roadmap/">
              <Package size={20} />
              <div>
                <strong>The universal roadmap</strong>
                <p>What’s real, and what comes next.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <a href={`${repository}/tree/main/docs`}>
              <Code2 size={20} />
              <div>
                <strong>Go deeper in the source</strong>
                <p>Design, runtime and test evidence.</p>
              </div>
              <ArrowUpRight size={17} />
            </a>
          </div>
        </section>
        <div className="doc-bottom">
          <span>Grounded in the repository’s implementation reports.</span>
          <a href={`${repository}/issues`}>
            Improve this guide
            <ArrowUpRight size={12} />
          </a>
        </div>
      </article>
    </div>
  );
}
