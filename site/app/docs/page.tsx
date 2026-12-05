import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  BookOpen,
  ChevronRight,
  CircleHelp,
  Code2,
  Info,
  Package,
  Sparkles,
  Terminal,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";

export const metadata: Metadata = {
  title: "Documentation",
  description:
    "Get started with Mozhi. Choose your CLI, learn scalar syntax, and build and verify MZX packages.",
};
const sections: {
  label: string;
  links: { id: string; name: string; page?: string; href?: string }[];
}[] = [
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
      { id: "compiler", name: "Compiler & interpreter" },
      { id: "stdin", name: "Terminal input" },
    ],
  },
  {
    label: "GUIDES",
    links: [
      {
        id: "language-guide",
        name: "Language guide (by example)",
        href: "/docs/language/",
      },
      { id: "cli-guide", name: "The mz developer guide", href: "/docs/cli/" },
      {
        id: "import-guide",
        name: "Import features guide",
        href: "/docs/import/",
      },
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
  {
    label: "FUTURES",
    links: [
      {
        id: "languages",
        name: "Multi-language integration",
        page: "futures",
      },
      { id: "animation", name: "Virtual animation", page: "futures" },
      { id: "expressions", name: "3D animation expressions", page: "futures" },
    ],
  },
  {
    label: "INTEGRATION",
    links: [
      {
        id: "overview",
        name: "Cross-language overview",
        href: "/docs/integration/#overview",
      },
      {
        id: "architecture",
        name: "Architecture layers",
        href: "/docs/integration/#architecture",
      },
      { id: "c-cpp", name: "C and C++", href: "/docs/integration/#c-cpp" },
      { id: "python", name: "Python", href: "/docs/integration/#python" },
      { id: "rust", name: "Rust", href: "/docs/integration/#rust" },
      { id: "nodejs", name: "Node.js", href: "/docs/integration/#nodejs" },
      {
        id: "mzx",
        name: "MZX interoperability",
        href: "/docs/integration/#mzx",
      },
      {
        id: "testing",
        name: "Tests and compatibility",
        href: "/docs/integration/#testing",
      },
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
            {section.links.map((link) =>
              link.href ? (
                <Link href={link.href} key={link.id}>
                  {link.name}
                </Link>
              ) : link.page ? (
                <Link href={`/${link.page}/#${link.id}`} key={link.id}>
                  {link.name}
                </Link>
              ) : (
                <a href={`#${link.id}`} key={link.id}>
                  {link.name}
                </a>
              ),
            )}
          </div>
        ))}
        <Link className="sidebar-reference" href="/releases/">
          Release compatibility
          <ArrowRight size={13} />
        </Link>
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
            Mozhi is proprietary closed-source software. To try the previously
            published full-language CLI, use Node.js 22+ and the npm
            installation below. Check the terms supplied with that release and
            verify the installed version (<code>mz --version</code>) before
            following profile-specific commands.
          </p>
          <CodeBlock
            title="Install the published CLI"
            code="npm install -g @crossberryweb/mozhi"
          />
          <p>
            Run <code>mz --version</code> to identify your installed CLI. Native
            3.12 is available as an experimental native binary release; its
            package and standalone commands below require that matching runtime
            and are not supported by the npm 3.10 CLI.
          </p>
          <p>
            On Ubuntu or Debian, the{" "}
            <Link href="/install">official verified Linux installer</Link>{" "}
            installs native 3.12 without Node.js. It does not include
            npm-launcher package/app commands.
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
              <span className="tag tag-green">EXPERIMENTAL NATIVE RELEASE</span>
              <h3>Native 3.12.0</h3>
              <p>
                Scalar syntax, Rust native JIT, stdin, MIR and the new MZX
                package core, published for Linux x86_64 and ARM64. No imports,
                web APIs or foreign adapters in this profile.
              </p>
            </div>
            <div>
              <span className="tag">EARLIER NATIVE PUBLICATION</span>
              <h3>Native 3.11.0</h3>
              <p>
                The NXC runtime <code>admin/mozhi@3.11.0</code> supports the
                earlier scalar toolchain. It cannot read new package 2.0
                containers. The earlier NXC installer remains 3.11-only; the
                website binary installer is separate.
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
                title="Install the published npm CLI"
                code="npm install -g @crossberryweb/mozhi"
              />
            </div>
          </div>
          <p>
            The broader interpreter is implemented in C++17, with its existing
            3.10.0 version kept separate from the Rust native scalar toolchain.
            Implementation changes do not imply a newly published npm binary.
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
            profile-specific installation and CLI guidance on this site.
          </p>
          <Link className="text-link" href="/docs/language/">
            Read the categorized language guide
            <ArrowRight size={15} />
          </Link>
          <Link className="text-link" href="/playground/">
            Run examples in the playground
            <ArrowRight size={15} />
          </Link>
        </section>
        <section id="compiler" className="doc-section">
          <h2>Compiler &amp; interpreter</h2>
          <p>
            The native scalar toolchain is implemented in Rust: supported Mozhi
            programs pass through typed MIR and verification before execution by
            a lazy native JIT. Existing W^X, fuel, depth and output protections
            remain part of that runtime. The broader C++17 interpreter provides
            the separate full-language web, package and app profile.
          </p>
          <p>
            MZX package version 2.0, legacy MIR version 1.0 and scalar runtime
            ABI 1 are separate compatibility contracts. The proposed foreign
            module ABI, export registration and language adapters are planned,
            not usable APIs today. Native modules are not inherently sandboxed.
          </p>
          <p>
            Current package-core validation is Linux x86_64. The existing native
            architecture also targets AArch64, but the newest changes are not
            certified there. WASM and new OS backends remain planned.
          </p>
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
          <p>
            Package 2.0 uses a 96-byte header and a single 64-byte artifact
            index, with a maximum total size of 16 MiB. Its manifest identifies
            the scalar profile and minimum runtime. Unknown versions, flags,
            kinds, targets, noncanonical offsets, trailing bytes and corrupt
            inner MIR are rejected. The scalar runtime ABI remains 1; proposed
            foreign adapters use a separate, not-yet-implemented ABI contract.
          </p>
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
            <Link href="/docs/language/">
              <Code2 size={20} />
              <div>
                <strong>The language guide</strong>
                <p>
                  Categorized examples: variables, printing, functions, loops,
                  strings, arrays, maps, math and imports.
                </p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/docs/cli/">
              <Terminal size={20} />
              <div>
                <strong>The mz developer guide</strong>
                <p>Every CLI command, per profile, with real output.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/docs/import/">
              <Package size={20} />
              <div>
                <strong>Import features guide</strong>
                <p>
                  import python — grammar, subset, diagnostics and security.
                </p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/roadmap/">
              <Package size={20} />
              <div>
                <strong>The universal roadmap</strong>
                <p>What’s real, and what comes next.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/futures/">
              <Sparkles size={20} />
              <div>
                <strong>Language futures</strong>
                <p>
                  Multi-language integration and animation expressions, before
                  they exist.
                </p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/releases/#validation">
              <Code2 size={20} />
              <div>
                <strong>Understand release validation</strong>
                <p>Runtime profiles and platform limitations.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
          </div>
        </section>
        <div className="doc-bottom">
          <span>Profile-specific documentation for the Mozhi toolchain.</span>
          <Link href="/legal/">
            Software terms
            <ArrowRight size={12} />
          </Link>
        </div>
      </article>
    </div>
  );
}
