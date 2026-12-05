import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  Boxes,
  ChevronRight,
  Info,
  Package,
  Replace,
  Terminal,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";

export const metadata: Metadata = {
  title: "The mz developer guide — every command",
  description:
    "The complete Mozhi CLI guide: run, lint, fmt, test, build, import, new, dev, serve, the REPL and diagnostics — with honest per-profile notes.",
};

const PROFILES = [
  {
    tag: "INTERPRETER CLI",
    name: "Mozhi 3.11.x (interpreter)",
    text: "The full-language runtime: this guide’s default. Ships run, lint, fmt, test, build, import, new, dev, serve and the REPL. Built from source with make -C interpreter.",
    live: true,
  },
  {
    tag: "EXPERIMENTAL NATIVE",
    name: "Mozhi 3.12.0 (native scalar)",
    text: "The Rust scalar toolchain with the MZX 2.0 package core and standalone builds. It runs a deliberately smaller scalar subset and has different build commands.",
    live: true,
  },
  {
    tag: "PUBLISHED NPM CLI",
    name: "Mozhi 3.10.0 (npm)",
    text: "The published full-language CLI for Node.js 22+. Owns the npm-era package, app and web commands. Install it with npm install -g @crossberryweb/mozhi.",
    live: true,
  },
];

export default function CliGuide() {
  return (
    <div className="container docs-layout">
      <aside className="docs-sidebar">
        <Link href="/docs/cli/" className="sidebar-title">
          <Terminal size={17} />
          mz guide
        </Link>
        <div className="sidebar-group">
          <span>THE COMMANDS</span>
          <a href="#profiles">Choose your binary</a>
          <a href="#run">Run a program</a>
          <a href="#stdin">Stdin, pipes, heredocs</a>
          <a href="#quality">Lint, format, test</a>
          <a href="#build">Build &amp; package</a>
          <a href="#import">Import a foreign file</a>
          <a href="#projects">Projects</a>
          <a href="#repl">The REPL</a>
          <a href="#flags">Global flags</a>
          <a href="#diagnostics">Diagnostics</a>
          <a href="#cheatsheet">Cheat sheet</a>
        </div>
        <Link className="sidebar-reference" href="/docs/language/">
          Language guide
          <ArrowRight size={13} />
        </Link>
        <div className="sidebar-tip">
          <Info size={17} />
          <strong>Check your version first.</strong>
          <p>
            Run <code>mz --version</code>. Commands differ between profiles —
            each section says which binary it applies to.
          </p>
        </div>
      </aside>
      <article className="docs-article">
        <div className="breadcrumbs">
          <Terminal size={12} />
          <span>Documentation</span>
          <ChevronRight size={12} />
          <span>mz developer guide</span>
        </div>
        <header className="doc-intro">
          <span className="kicker">
            <span />
            ONE COMMAND LINE, END TO END
          </span>
          <h1>The mz developer guide.</h1>
          <p>
            Everything the <code>mz</code> (or identically, <code>mozhi</code>)
            command accepts, organized the way you will actually use it: run,
            check, build, import, inspect, verify. Every command shown was
            executed against a real build.
          </p>
        </header>

        <section id="profiles" className="doc-section">
          <h2>
            <span>01</span>Choose your binary
          </h2>
          <p>
            Three profiles share one command name. The section labels below
            always say which profile they describe.
          </p>
          <div className="profile-list">
            {PROFILES.map((p) => (
              <div key={p.name}>
                <span className={`tag ${p.live ? "tag-green" : ""}`}>
                  {p.tag}
                </span>
                <h3>{p.name}</h3>
                <p>{p.text}</p>
              </div>
            ))}
          </div>
          <CodeBlock title="Always check first" code="mz --version" />
        </section>

        <section id="run" className="doc-section">
          <h2>
            <span>02</span>Run a program
          </h2>
          <p>
            Four spellings, one behavior — program output goes to stdout and
            diagnostics go to stderr, so both pipe independently. A failing
            program exits with status 1.
          </p>
          <CodeBlock
            title="hello.mz"
            language="mozhi"
            code={
              'echo("Hello, world!")\n\nfn add(a, b) {\n    return a + b\n}\necho(add(20, 22))'
            }
          />
          <CodeBlock
            title="All equivalent (interpreter CLI)"
            code={
              "mz run hello.mz\nmozhi run hello.mz\nmz hello.mz\nmozhi hello.mz"
            }
          />
          <div className="expected-output">
            <span>
              <Terminal size={13} />
              Expected output
            </span>
            <pre>{"Hello, world!\n42"}</pre>
          </div>
          <p>
            Running <code>mz run</code> with no file uses the current
            directory’s <code>mozhi.toml</code> project settings, falling back
            to <code>main.mz</code>. An explicit path bypasses project settings.
          </p>
        </section>

        <section id="stdin" className="doc-section">
          <h2>
            <span>03</span>Stdin, pipes and heredocs (native 3.12)
          </h2>
          <p>
            The <b>native 3.12 CLI</b> accepts source on stdin, so a quick idea
            does not need a file. Source input is UTF-8 and bounded to 1 MiB —
            the same compiler pipeline runs, with the same protections.
          </p>
          <CodeBlock
            title="Native 3.12 — no file required"
            code={
              "mz - <<'MZ'\necho(\"Hello from the terminal\")\nlet value = 100\necho(value * 2)\nMZ\n\ncat hello.mz | mz run -"
            }
          />
          <p>
            Use <code>mz check -</code> to check without running, or{" "}
            <code>mz build - -o program.mzx</code> to package stdin directly.
          </p>
          <p>
            Scope note: the source-built interpreter CLI answers{" "}
            <code>CLI002</code> for stdin forms today. Run <code>mz help</code>{" "}
            to list exactly what your binary accepts.
          </p>
        </section>

        <section id="quality" className="doc-section">
          <h2>
            <span>04</span>Lint, format, test
          </h2>
          <p>
            The interpreter CLI ships the everyday quality commands. None of
            them run your program; they parse, report and re-indent. (A
            dedicated <code>check</code> command exists on the native 3.12 CLI;
            the interpreter answers <code>CLI002</code> for it —{" "}
            <code>mz lint</code> is its parse-checking stand-in.)
          </p>
          <CodeBlock
            title="Interpreter CLI"
            code={
              "mz lint src/             # parse checks + basic warnings\nmz fmt src/              # re-indent .mz files in place\nmz test                  # run *.test.mz in tests/\nmz test my-tests/        # or any directory"
            }
          />
          <p>
            <code>mz test</code> discovers <code>*.test.mz</code> files and runs
            them with the built-in assertion builtins — <code>assert</code>,{" "}
            <code>assert_eq</code>, <code>assert_ne</code>,{" "}
            <code>assert_null</code> — so a failing test fails loudly.
          </p>
          <CodeBlock
            title="a tiny test file"
            language="mozhi"
            code={
              "fn add(a, b) {\n    return a + b\n}\nassert_eq(add(20, 22), 42)\nassert(add(1, 1) == 2)"
            }
          />
        </section>

        <section id="build" className="doc-section">
          <h2>
            <span>05</span>Build and package
          </h2>
          <p>
            “Build” means different things per profile. Pick your row and stay
            in it — the flags are not interchangeable.
          </p>
          <h3>Interpreter CLI — project builds</h3>
          <p>
            <code>mz build</code> is project-driven: it reads{" "}
            <code>mozhi.toml</code>, uses <code>[project] entry</code> (default{" "}
            <code>main.mz</code>), resolves every import recursively, and
            verifies them before writing anything.
          </p>
          <CodeBlock
            title="mozhi.toml"
            code={
              '[project]\nname = "my-project"\nentry = "main.mz"\n\n[build]\nmode = "interpreter"\noutput = "app.mzx"'
            }
          />
          <CodeBlock
            title="Build, then run the artifact"
            code={
              "mz build --mode interpreter -o app.mzx\n# build: verified 1 file(s), wrote app.mzx\nmz run app.mzx\nmz build --release                # or --debug\nmz build --mode native -o app     # needs the native backend (Rust toolchain)"
            }
          />
          <p>
            In interpreter mode the artifact is an MZX-wrapped program you run
            with <code>mz run app.mzx</code> — <b>not</b> with{" "}
            <code>./app.mzx</code>, and <code>chmod +x</code> cannot turn a MIR
            artifact into an executable.
          </p>
          <h3>Native 3.12 — verified packages and standalone executables</h3>
          <CodeBlock
            title="Package 2.0 flow"
            code={
              "mz build hello.mz --format mzx --mode portable -o hello.mzx\nmz inspect hello.mzx\nmz verify hello.mzx\nmz hello.mzx\n\nmz build hello.mzx --format bin --mode native -o hello\n./hello"
            }
          />
          <div className="callout callout-warm">
            <Info size={18} />
            <div>
              <strong>Portable ≠ universal</strong>
              <p>
                “Portable” means architecture-independent scalar MIR data, not
                execution on every OS. A matching native runtime is still
                required, and standalone builds are host-target ELF, not AOT
                cross-compilation. Details in{" "}
                <Link href="/docs/#packages">MZX packages</Link>.
              </p>
            </div>
          </div>
        </section>

        <section id="import" className="doc-section">
          <h2>
            <span>06</span>Import a foreign source file
          </h2>
          <p>
            The interpreter CLI converts foreign source to reviewable Mozhi
            source. The converted file is ordinary <code>.mz</code> — read it,
            edit it, commit it.
          </p>
          <CodeBlock
            title="Convert a python module"
            code={
              "mz import modules/math.py --to mz\nmz import modules/math.py --to mz -o out/math.mz"
            }
          />
          <p>
            Without <code>-o</code>, the conversion prints to stdout. The full
            grammar, the python v0.1 subset, diagnostics and the security model
            live in the <Link href="/docs/import/">Import features guide</Link>.
            Other languages (<code>javascript</code>, <code>rust</code>,{" "}
            <code>go</code>, …) are grammar-reserved: importing one reports{" "}
            <code>MZFR001</code> today rather than pretending.
          </p>
        </section>

        <section id="projects" className="doc-section">
          <h2>
            <span>07</span>Projects
          </h2>
          <p>
            A project is a directory with a <code>mozhi.toml</code>. It gives{" "}
            <code>mz run</code> and <code>mz build</code> their defaults so you
            stop typing paths.
          </p>
          <CodeBlock
            title="Interpreter CLI"
            code={
              "mz new my-project                 # web template by default\nmz new my-project --template minimal\nmz dev                            # run with auto-reload\nmz serve --host 0.0.0.0 --port 8000  # run without reload"
            }
          />
          <p>
            <code>mz new</code> scaffolds a working project — the web template
            creates a <code>main.mz</code> with a small server; minimal keeps to
            a single file. <code>mz dev</code> watches for changes and re-runs;{" "}
            <code>mz serve</code> is the same without the watcher.
          </p>
        </section>

        <section id="repl" className="doc-section">
          <h2>
            <span>08</span>The REPL
          </h2>
          <p>
            Run <code>mz</code> with no arguments and the interactive REPL
            starts — the quickest way to test one line of language behavior:
          </p>
          <CodeBlock
            title="Interactive"
            code={
              "mz\n# let answer = 6 * 7\n# echo(answer)\n# exit with Ctrl-D"
            }
          />
        </section>

        <section id="flags" className="doc-section">
          <h2>
            <span>09</span>Global flags
          </h2>
          <p>
            Global options go <b>before</b> any command and apply to
            diagnostics, not to your program:
          </p>
          <div className="doc-table-wrap">
            <table className="doc-table">
              <thead>
                <tr>
                  <th>Flag</th>
                  <th>Effect</th>
                </tr>
              </thead>
              <tbody>
                <tr>
                  <td>
                    <code>--json</code>
                  </td>
                  <td>
                    machine-readable diagnostics (JSON) on stderr — place it
                    before the command
                  </td>
                </tr>
                <tr>
                  <td>
                    <code>--no-color</code> / <code>--color</code>
                  </td>
                  <td>force plain-text or ANSI-colored diagnostics</td>
                </tr>
                <tr>
                  <td>
                    <code>--verbose</code>
                  </td>
                  <td>
                    also show grouped / cascade diagnostics that are normally
                    summarized
                  </td>
                </tr>
                <tr>
                  <td>
                    <code>--no-ai</code> / <code>--ai</code>
                  </td>
                  <td>
                    control the free AI diagnosis pass (default: interactive
                    runs)
                  </td>
                </tr>
              </tbody>
            </table>
          </div>
          <CodeBlock
            title="JSON diagnostics for tooling"
            code={"mz --json check broken.mz"}
          />
        </section>

        <section id="diagnostics" className="doc-section">
          <h2>
            <span>10</span>Reading diagnostics
          </h2>
          <p>
            Every error carries a stable code, a pointer into your source, a
            reason, a suggested fix, and a docs URL. Codes are stable — build
            tooling and scripts can rely on them:
          </p>
          <CodeBlock
            title="A real diagnostic (verbatim)"
            code={
              "error[NAME001]: undefined variable\n  --> broken.mz:2:7\n2 | echo(gretting)\n  |       ^^^^^^^^\n  |\nreason: Undefined variable: gretting\nhelp:  declare it first, e.g. 'let gretting = ...', or check for typos\ndocs:  https://crossberry-in.github.io/mozhi-doc/errors/NAME001"
            }
          />
          <p>
            Machine consumers can pass <code>--json</code> for the same
            diagnostics as structured data with a stable schema version.
          </p>
          <p>
            The browser playground reports the same codes for the same mistakes
            — try <code>echo(nothing)</code> there and compare.
          </p>
        </section>

        <section id="cheatsheet" className="doc-section">
          <h2>
            <span>11</span>Cheat sheet
          </h2>
          <CodeBlock
            title="The interpreter day in nine lines"
            code={
              "mz run hello.mz            # run a file\nmz run                     # run the project from mozhi.toml\nmz lint src/               # parse checks + warnings\nmz test                    # run the test suite\nmz fmt src/                # re-indent\nmz import mod.py --to mz   # convert foreign source\nmz build --mode interpreter -o app.mzx\nmz run app.mzx             # run the built artifact\nmz --json lint src/        # diagnostics as JSON"
            }
          />
          <p>
            For the native 3.12 day — <code>build --format mzx</code>,{" "}
            <code>inspect</code>, <code>verify</code>, standalone binaries — see{" "}
            <Link href="/docs/#packages">MZX packages</Link> and{" "}
            <Link href="/docs/#standalone">Standalone executables</Link>.
          </p>
        </section>

        <section id="next" className="doc-section">
          <h2>Where to go next.</h2>
          <div className="doc-next-links">
            <Link href="/docs/import/">
              <Replace size={20} />
              <div>
                <strong>Import features guide</strong>
                <p>The python frontend, its subset and the security model.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/docs/#packages">
              <Package size={20} />
              <div>
                <strong>MZX packages</strong>
                <p>The package 2.0 format, inspect and verify.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/playground/">
              <Boxes size={20} />
              <div>
                <strong>The playground</strong>
                <p>Try the language before installing anything.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
          </div>
        </section>
        <div className="doc-bottom">
          <span>Profile-specific, honestly scoped CLI documentation.</span>
          <Link href="/releases/">
            Release status
            <ArrowRight size={12} />
          </Link>
        </div>
      </article>
    </div>
  );
}
