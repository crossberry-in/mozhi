import { GithubIcon } from "@/components/github-icon";
import Link from "next/link";
import {
  ArrowDown,
  ArrowRight,
  ArrowUpRight,
  Box,
  Braces,
  Check,
  ChevronRight,
  Code2,
  Cpu,
  GitBranch,
  Leaf,
  MoveUpRight,
  PackageCheck,
  Waypoints,
} from "lucide-react";
import { ExampleWindow, Faq, InstallCommand } from "@/components/ui";
import { repository } from "@/lib/content";

export default function Home() {
  return (
    <>
      <section className="hero">
        <div className="container hero-grid">
          <div className="hero-copy">
            <Link href="/releases/" className="eyebrow-pill">
              <span className="status-dot" />A language. A work in progress.
              <ChevronRight size={13} />
            </Link>
            <h1>
              A small language.
              <br />A bigger{" "}
              <span className="hero-word">
                possibility
                <svg
                  viewBox="0 0 400 16"
                  preserveAspectRatio="none"
                  aria-hidden="true"
                >
                  <path d="M3 11 Q185 -3 397 9 M47 15 Q225 2 361 13" />
                </svg>
              </span>
              <span className="hero-period">.</span>
            </h1>
            <p className="hero-description">
              Meet Mozhi. Familiar syntax, a native heart, and the freedom to
              build something that’s yours.
            </p>
            <div className="hero-buttons">
              <Link className="button button-green" href="/docs/">
                Start building
                <ArrowRight size={17} />
              </Link>
              <a
                className="button button-light"
                href={repository}
                target="_blank"
                rel="noreferrer"
              >
                <GithubIcon size={17} />
                Explore the source
                <ArrowUpRight size={14} />
              </a>
            </div>
            <InstallCommand />
            <div className="hero-meta">
              <span>
                <Check size={13} />
                MIT licensed
              </span>
              <span>
                <Check size={13} />
                Built in the open
              </span>
              <span>
                <Check size={13} />
                Made for the curious
              </span>
            </div>
          </div>
          <div className="hero-visual">
            <div className="hero-orbit orbit-one" />
            <div className="hero-orbit orbit-two" />
            <div className="floating-label">
              <span className="label-spark">✳</span>Less ceremony. More making.
            </div>
            <ExampleWindow />
            <div className="hero-sticker">
              <img
                src="/brand/mozhi-logo.png"
                width="42"
                height="42"
                alt="Mozhi logo"
              />
              <div>
                <strong>Hello, possibilities.</strong>
                <span>One .mz file at a time.</span>
              </div>
              <MoveUpRight size={19} />
            </div>
            <span className="visual-caption">
              <span className="little-cross">+</span> Your next idea starts
              here.
            </span>
          </div>
        </div>
        <div className="container hero-bottom">
          <span>FROM A FIRST LINE TO WHAT’S NEXT</span>
          <a href="#why-mozhi" aria-label="Explore why Mozhi">
            <ArrowDown size={16} />
          </a>
          <span className="hero-tamil" lang="ta">
            மொழி <span>means language.</span>
          </span>
        </div>
      </section>
      <section className="principles-strip">
        <div className="container">
          <span>
            <Braces size={19} />
            Readable by design
          </span>
          <i />
          <span>
            <Cpu size={19} />A native foundation
          </span>
          <i />
          <span>
            <PackageCheck size={19} />
            Verifiable packages
          </span>
          <i />
          <span>
            <GitBranch size={19} />
            An open roadmap
          </span>
        </div>
      </section>
      <section className="section container" id="why-mozhi">
        <div className="section-top">
          <div>
            <span className="kicker">
              <span />
              WHY MOZHI
            </span>
            <h2>
              Room for your ideas.
              <br />
              Not unnecessary complexity.
            </h2>
          </div>
          <p>
            Start with something familiar. Explore what’s underneath. Help shape
            what comes next.
          </p>
        </div>
        <div className="feature-grid">
          <article className="feature-card feature-read">
            <div className="feature-icon">
              <Code2 size={23} />
            </div>
            <h3>
              Feels familiar.
              <br />
              Stays out of your way.
            </h3>
            <p>
              Clear variables, simple functions and readable control flow. Get
              to the interesting part: your idea.
            </p>
            <div className="mini-code">
              <span className="syn-keyword">let</span> possibility ={" "}
              <span className="syn-number">42</span>
              <br />
              <span className="syn-function">echo</span>(possibility)
              <span className="mini-code-cursor" />
            </div>
            <Link href="/docs/#language">
              Meet the language
              <ArrowUpRight size={16} />
            </Link>
          </article>
          <article className="feature-card feature-native">
            <div className="feature-icon">
              <Cpu size={23} />
            </div>
            <h3>
              A native heart.
              <br />
              Built with intention.
            </h3>
            <p>
              A Rust-based scalar toolchain with typed MIR and a lazy native
              JIT. A C++17 interpreter for the broader language.
            </p>
            <div className="pipeline">
              <span>.mz</span>
              <ArrowRight size={16} />
              <span>MIR</span>
              <ArrowRight size={16} />
              <span className="pipeline-native">
                <Cpu size={14} />
                Native
              </span>
            </div>
            <Link href="/docs/#profiles">
              Understand the profiles
              <ArrowUpRight size={16} />
            </Link>
          </article>
          <article className="feature-card feature-package">
            <div className="feature-icon">
              <Box size={23} />
            </div>
            <h3>
              Build it.
              <br />
              Know what’s inside.
            </h3>
            <p>
              Package scalar MIR in an integrity-checked MZX container. Inspect
              and verify it before choosing to run it.
            </p>
            <div className="package-visual">
              <div className="package-box">
                <Box size={26} strokeWidth={1.3} />
                <span>app.mzx</span>
              </div>
              <div className="package-check">
                <Check size={12} />
                SHA256 verified
              </div>
              <span className="package-line" />
            </div>
            <Link href="/docs/#packages">
              Explore MZX packages
              <ArrowUpRight size={16} />
            </Link>
          </article>
        </div>
      </section>
      <section className="build-section">
        <div className="container build-grid">
          <div>
            <span className="kicker">
              <span />
              FROM SOURCE TO SOMETHING REAL
            </span>
            <h2>
              Write a little.
              <br />
              Make a lot possible.
            </h2>
            <p>
              You don’t need a big setup to explore a small idea. Write a file,
              run it, and keep going.
            </p>
            <Link className="text-link" href="/docs/">
              Your first five minutes
              <ArrowUpRight size={16} />
            </Link>
            <div className="build-note">
              <Leaf size={17} />
              <span>No magic. Just a clear path from code to output.</span>
            </div>
          </div>
          <div className="steps">
            <article>
              <span className="step-number">01</span>
              <div>
                <h3>Make it yours.</h3>
                <p>Start with a simple source file.</p>
                <div className="step-command">
                  <span className="file-label">
                    <Code2 size={14} />
                    hello.mz
                  </span>
                  <code>
                    echo(<span>"Hello, world!"</span>)
                  </code>
                </div>
              </div>
            </article>
            <article>
              <span className="step-number">02</span>
              <div>
                <h3>See it come to life.</h3>
                <p>Run it with your chosen Mozhi CLI.</p>
                <div className="step-command">
                  <code>
                    <span className="prompt">$</span> mz run hello.mz
                  </code>
                  <span className="step-output">Hello, world!</span>
                </div>
              </div>
            </article>
            <article>
              <span className="step-number">03</span>
              <div>
                <h3>Take the next step.</h3>
                <p>On native 3.12, build a verified package.</p>
                <div className="step-command">
                  <code>
                    <span className="prompt">$</span> mz build hello.mz --format
                    mzx
                  </code>
                  <span className="step-result">
                    <Check size={12} />
                    hello.mzx
                  </span>
                </div>
              </div>
            </article>
          </div>
        </div>
      </section>
      <section className="section container future-section">
        <div className="future-card">
          <div className="future-copy">
            <span className="kicker">
              <span />A BIGGER PICTURE
            </span>
            <h2>
              One project.
              <br />
              More possibilities.
            </h2>
            <p>
              The Universal Build System is our next chapter: a path toward
              connecting languages and building for more platforms, without
              replacing Mozhi’s native foundation.
            </p>
            <div className="future-badge">
              <span className="status-dot" />
              Phase 1 implemented<span>·</span>More ahead
            </div>
            <Link className="button button-dark" href="/roadmap/">
              See what we’re building
              <ArrowUpRight size={16} />
            </Link>
          </div>
          <div
            className="future-diagram"
            aria-label="Universal build roadmap: current MZX core, planned foreign adapters and platforms"
          >
            <div className="diagram-orbit" />
            <span className="diagram-node node-one">
              C / C++<span>planned</span>
            </span>
            <span className="diagram-node node-two">
              Rust / Go<span>planned</span>
            </span>
            <span className="diagram-node node-three">
              Python / Zig<span>planned</span>
            </span>
            <span className="diagram-node node-four">
              WASM<span>planned</span>
            </span>
            <div className="diagram-center">
              <img src="/brand/mozhi-logo.png" alt="" width="65" height="65" />
              <strong>Mozhi</strong>
              <span>MZX package core</span>
            </div>
            <span className="diagram-caption">
              <Waypoints size={13} />A roadmap, not a portability claim.
            </span>
          </div>
        </div>
      </section>
      <section className="section container faq-section">
        <div>
          <span className="kicker">
            <span />A FEW GOOD QUESTIONS
          </span>
          <h2>
            Curiosity looks
            <br />
            good on you.
          </h2>
          <p>Something else on your mind?</p>
          <a className="text-link" href={`${repository}/issues`}>
            Let’s talk on GitHub
            <ArrowUpRight size={16} />
          </a>
        </div>
        <Faq
          items={[
            {
              question: "What is Mozhi?",
              answer: (
                <p>
                  Mozhi is a programming language project with a full-language
                  interpreter, web and package tooling, and an experimental
                  native scalar compiler/runtime. The name{" "}
                  <span lang="ta">மொழி</span> means “language” in Tamil.
                </p>
              ),
            },
            {
              question: "Which version should I start with?",
              answer: (
                <p>
                  Use npm 3.10.0 for the published full-language CLI (Node.js
                  22+). Build native 3.12.0 from source to explore the scalar
                  JIT and MZX package core. They support different features.{" "}
                  <Link href="/docs/#profiles">Compare the profiles.</Link>
                </p>
              ),
            },
            {
              question:
                "Does “universal” mean every language and platform works now?",
              answer: (
                <p>
                  No. Phase 1 implements a bounded, verified scalar MIR package.
                  Foreign adapters, embedded Python, WASM execution and new OS
                  backends are planned, not currently available.{" "}
                  <Link href="/roadmap/">See the roadmap.</Link>
                </p>
              ),
            },
            {
              question: "Can I run Mozhi in this browser?",
              answer: (
                <p>
                  Not yet. The <Link href="/playground/">example explorer</Link>{" "}
                  shows source and reference output, not browser execution. Copy
                  an example and run it with the real CLI.
                </p>
              ),
            },
            {
              question: "How can I contribute?",
              answer: (
                <p>
                  Read the source, try the documented examples, report a
                  reproducible issue or open a focused pull request. Mozhi’s
                  repository is MIT licensed, and its roadmap is open to
                  explore.
                </p>
              ),
            },
          ]}
        />
      </section>
      <section className="container cta-section">
        <div className="cta-card">
          <div className="cta-symbol" aria-hidden="true">
            ✳
          </div>
          <span className="kicker">BIG IDEAS START SMALL</span>
          <h2>
            Your next <span>“what if”</span>
            <br />
            starts with a line of code.
          </h2>
          <div className="hero-buttons">
            <Link className="button button-green" href="/docs/">
              Write your first line
              <ArrowRight size={16} />
            </Link>
            <a className="button button-light" href={repository}>
              <GithubIcon size={17} />
              Build with us
              <ArrowUpRight size={13} />
            </a>
          </div>
          <span className="cta-signoff">
            Open. Thoughtful. A little more possible.
          </span>
        </div>
      </section>
    </>
  );
}
