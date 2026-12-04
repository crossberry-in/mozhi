import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  BookOpen,
  ChevronRight,
  CircleAlert,
  Code2,
  Info,
  ShieldCheck,
  Terminal,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";

export const metadata: Metadata = {
  title: "Import features guide — running other languages from Mozhi",
  description:
    "The import grammar, the python frontend v0.1 subset, diagnostics, limits and the security model — everything import can and cannot do, honestly scoped.",
};

const LANGUAGES: {
  lang: string;
  ext: string;
  status: string;
  live: boolean;
}[] = [
  {
    lang: "python",
    ext: ".py",
    status: "Implemented · frontend v0.1",
    live: true,
  },
  {
    lang: "javascript",
    ext: ".js",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "typescript",
    ext: ".ts",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "c",
    ext: ".c",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "cpp",
    ext: ".cpp",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "rust",
    ext: ".rs",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "go",
    ext: ".go",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "java",
    ext: ".java",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "zig",
    ext: ".zig",
    status: "Grammar reserved · MZFR001 today",
    live: false,
  },
  {
    lang: "lua · ruby · php · kotlin · swift · csharp",
    ext: "—",
    status: "Names reserved",
    live: false,
  },
];

const STATEMENTS: [string, string][] = [
  [
    "def name(a, b): / def name(a, b=expr):",
    "fn name(a, b) { ... } with default arguments",
  ],
  ["if / elif / else", "if { } else if { } else { }"],
  ["while cond:", "while cond { }"],
  ["for x in iterable:", "for x in iterable { }"],
  [
    "for i in range(n / a,b / a,b,s)",
    "C-style for i = 0; i < n; i += 1 (step must be a non-zero integer literal)",
  ],
  ["break / continue / return / pass", "same (pass emits nothing)"],
  ["x = expr, x[i] = expr", "same"],
  ["x += -= *= /= %= expr", "same, with Mozhi operators"],
  ["x //= e", "x = math.floor(float(x) / float(e))"],
  ["x **= e", "x = x ** e"],
];

const EXPRESSIONS: [string, string][] = [
  ["True / False / None", "true / false / null"],
  ["and / or / not", "same keywords"],
  [
    "== != < <= > >= and + - * and **",
    "same (** is right-assoc, -x**2 == -(x**2))",
  ],
  [
    '[1, 2, 3] and {"k": v} and a[i] and obj.attr',
    "arrays, maps, indexing and attribute access",
  ],
  ["print(x) / print()", "echo(x) / echo()"],
  ["len(x)", "(x).len() — works on arrays, strings and maps"],
  [
    "str(x) / int(x) / float(x) / ord(x)",
    "string(x) / int(x) / float(x) / ord(x)",
  ],
  ["chr(x)", "char(x)"],
  ["sum(iterable)", "math.sum(iterable) (adds import math to the module)"],
  [
    "abs min max round sqrt floor ceil pow exp log ln sin cos tan asin acos atan",
    "passthrough (arity-checked)",
  ],
  [
    "s.upper(), s.replace(a, b) …",
    "Mozhi string methods (upper, lower, trim, contains, replace, split, len)",
  ],
];

const REJECTED = [
  "classes, nested def, try/except/finally, lambda, global/nonlocal",
  "import/from inside Python source, decorators",
  'f-strings and any string prefix (f"…", r"…", b"…")',
  "bitwise operators (~ & | ^ << >>), walrus :=, is, chained comparisons",
  "keyword arguments, star-args, slices (a[1:2]), tuples, sets",
  "open(), input(), sorted(), map/filter/zip/enumerate and the rest of the stdlib surface",
  "hex/octal/binary/underscore numeric literals, imaginary literals",
  "print() with more than one argument, range() with a non-literal or zero step",
  "integer literals outside the 64-bit range, unsupported string escapes",
  "for c in <string> (the runtime iterates arrays and maps)",
];

const DIAGNOSTICS: [string, string][] = [
  ["PYFR001", "construct outside the v0.1 subset (the construct is named)"],
  ["PYFR002", "parse or indentation error in the Python source"],
  ["PYFR003", "resource limit hit (source size, token count, nesting depth)"],
  ["PYFR004", "semantic or arity problem (print with 2 args, bad range step)"],
  ["PYFR005", "numeric literal out of the 64-bit range"],
  ["MZFR001", "language frontend not implemented in this build"],
  ["IMPORT001", "imported module file not found"],
  ["IMPORT003", "unknown language in import <lang> …"],
  ["IMPORT004", "unsafe import path (absolute, .., backslash)"],
];

export default function ImportGuide() {
  return (
    <div className="container docs-layout">
      <aside className="docs-sidebar">
        <Link href="/docs/import/" className="sidebar-title">
          <Code2 size={17} />
          Import guide
        </Link>
        <div className="sidebar-group">
          <span>IMPORT FEATURES</span>
          <a href="#what">What import does</a>
          <a href="#grammar">The grammar</a>
          <a href="#languages">Languages</a>
          <a href="#subset">The python subset</a>
          <a href="#rejected">Rejected constructs</a>
          <a href="#cli">mz import</a>
          <a href="#milestone">The first milestone</a>
          <a href="#diagnostics">Diagnostics</a>
          <a href="#security">Security model</a>
          <a href="#status">Status &amp; roadmap</a>
        </div>
        <Link className="sidebar-reference" href="/docs/language/">
          Language guide
          <ArrowRight size={13} />
        </Link>
        <div className="sidebar-tip">
          <CircleAlert size={17} />
          <strong>Nothing is overstated here.</strong>
          <p>
            Everything marked “implemented” is covered by the test suites that
            ship with the interpreter. Everything else says so in plain text.
          </p>
        </div>
      </aside>
      <article className="docs-article">
        <div className="breadcrumbs">
          <Code2 size={12} />
          <span>Documentation</span>
          <ChevronRight size={12} />
          <span>Import guide</span>
        </div>
        <header className="doc-intro">
          <span className="kicker">
            <span />
            ONE PROJECT. MORE LANGUAGES.
          </span>
          <h1>Import features guide.</h1>
          <p>
            Mozhi can import source files written in other languages, convert
            them to Mozhi source, and run them with the Mozhi runtime — then
            package them with the existing MZX toolchain so the result runs on a
            computer that never had the original language installed.
          </p>
        </header>
        <div className="callout">
          <Info size={18} />
          <div>
            <strong>Honest scope, before anything else</strong>
            <p>
              The python frontend is version <b>v0.1</b> on the interpreter CLI
              (3.11.x): a real, tested subset — not all of Python. Fourteen
              other languages have their names reserved in the grammar but ship
              no frontend yet. Every table on this page separates the two.
            </p>
          </div>
        </div>

        <section id="what" className="doc-section">
          <h2>
            <span>01</span>What import actually does
          </h2>
          <p>
            A language import is a <b>source-level conversion</b>: the imported
            file is parsed by that language’s frontend and re-emitted as Mozhi
            source — the same text your own <code>.mz</code> files use. At run
            time the converted module is re-parsed by the Mozhi parser before
            anything executes, then bound as a namespace you call through the
            alias you chose.
          </p>
          <p>
            That design has a property worth pausing on: the receiver needs the
            Mozhi runtime and nothing else. No Python interpreter, no foreign
            toolchain, no subprocess at run time. Conversion happens where the
            sources live; execution happens wherever the Mozhi runtime runs.
          </p>
          <CodeBlock
            title="Three forms, one file"
            language="mozhi"
            code={
              '# 1. a native module (no file involved)\nimport math\n\n# 2. a foreign-language source file\nimport python "modules/math.py" as math\n\n# 3. a classic package import — unchanged\nimport helper from "lib/helper"\n\n# All three forms can coexist in one program.'
            }
          />
        </section>

        <section id="grammar" className="doc-section">
          <h2>
            <span>02</span>The grammar
          </h2>
          <CodeBlock
            title="Foreign import syntax"
            code={'import <language> "<relative-path>" as <alias>'}
          />
          <p>
            The rules are strict, and every violation is a positioned diagnostic
            rather than a surprise:
          </p>
          <div className="profile-list">
            <div>
              <span className="tag">LANGUAGE</span>
              <h3>One of the reserved names</h3>
              <p>
                <code>python</code> has a frontend; the other fourteen names are
                reserved and answer <code>MZFR001</code> until their frontends
                ship. An unknown name is a parse error (<code>IMPORT003</code>).
              </p>
            </div>
            <div>
              <span className="tag">PATH</span>
              <h3>Relative only, no escaping</h3>
              <p>
                No leading <code>/</code>, no <code>..</code> component, no
                backslashes (<code>IMPORT004</code>). The path resolves against
                the script’s directory first, then the current working
                directory. The extension must match the language.
              </p>
            </div>
            <div>
              <span className="tag">ALIAS</span>
              <h3>Mandatory</h3>
              <p>
                <code>as alias</code> is not optional. The alias becomes the
                namespace binding — <code>math.add(20, 22)</code> — so imported
                names can never collide silently with your own.
              </p>
            </div>
          </div>
        </section>

        <section id="languages" className="doc-section">
          <h2>
            <span>03</span>Which languages, which status
          </h2>
          <p>
            Grammar names are reserved up front so programs written today keep
            working as frontends arrive. Until then, an import of a
            not-yet-implemented language fails fast — it never half-works.
          </p>
          <div className="doc-table-wrap">
            <table className="doc-table">
              <thead>
                <tr>
                  <th>Language</th>
                  <th>Extension</th>
                  <th>Status</th>
                </tr>
              </thead>
              <tbody>
                {LANGUAGES.map((row) => (
                  <tr key={row.lang}>
                    <td>
                      <code>{row.lang}</code>
                    </td>
                    <td>
                      <code>{row.ext}</code>
                    </td>
                    <td>
                      {row.live && <span className="tag tag-green">LIVE</span>}{" "}
                      {row.status}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </section>

        <section id="subset" className="doc-section">
          <h2>
            <span>04</span>The python frontend v0.1 — supported subset
          </h2>
          <p>
            Conversion is a <b>real parse</b>: an indentation-aware tokenizer
            plus a recursive-descent parser emit Mozhi source text. Nothing is
            regex-based, no Python interpreter runs, and the original source is
            never executed during conversion.
          </p>
          <h3>Statements</h3>
          <div className="doc-table-wrap">
            <table className="doc-table">
              <thead>
                <tr>
                  <th>Python</th>
                  <th>Mozhi output</th>
                </tr>
              </thead>
              <tbody>
                {STATEMENTS.map(([py, mz]) => (
                  <tr key={py}>
                    <td>
                      <code>{py}</code>
                    </td>
                    <td>{mz}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
          <h3>Expressions, builtins and types</h3>
          <div className="doc-table-wrap">
            <table className="doc-table">
              <thead>
                <tr>
                  <th>Python</th>
                  <th>Mozhi output</th>
                </tr>
              </thead>
              <tbody>
                {EXPRESSIONS.map(([py, mz]) => (
                  <tr key={py}>
                    <td>
                      <code>{py}</code>
                    </td>
                    <td>{mz}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
          <p>
            Type mapping follows the values: Python <code>int</code> → Mozhi int
            (64-bit), <code>float</code> → double, <code>str</code> → string,{" "}
            <code>bool</code> → bool, <code>list</code> → array,{" "}
            <code>dict</code> → map.
          </p>
          <h3>Documented divergences (accepted, listed, tested)</h3>
          <div className="doc-table-wrap">
            <table className="doc-table">
              <thead>
                <tr>
                  <th>Python</th>
                  <th>Converted Mozhi</th>
                </tr>
              </thead>
              <tbody>
                <tr>
                  <td>
                    <code>7 / 2 == 3.5</code>
                  </td>
                  <td>
                    <code>7 / 2 == 3</code> — Mozhi <code>/</code> truncates on
                    two int operands; write <code>float(a) / float(b)</code> for
                    float division.
                  </td>
                </tr>
                <tr>
                  <td>
                    <code>round()</code> uses banker’s rounding
                  </td>
                  <td>
                    Mozhi <code>round()</code> is half-away-from-zero.
                  </td>
                </tr>
                <tr>
                  <td>
                    <code>a // b</code>
                  </td>
                  <td>
                    <code>math.floor(float(a) / float(b))</code> — exact within
                    double precision.
                  </td>
                </tr>
                <tr>
                  <td>
                    <code>a % b</code> (sign of divisor)
                  </td>
                  <td>
                    rewritten as <code>((a % b) + b) % b</code> — keep{" "}
                    <code>%</code> operands pure.
                  </td>
                </tr>
                <tr>
                  <td>
                    <code>for x in dict</code>
                  </td>
                  <td>Mozhi iterates map keys — matches Python.</td>
                </tr>
              </tbody>
            </table>
          </div>
        </section>

        <section id="rejected" className="doc-section">
          <h2>
            <span>05</span>Rejected constructs — never silently mistranslated
          </h2>
          <p>
            Everything outside the subset stops the conversion with a positioned{" "}
            <code>PYFR###</code> diagnostic pointing into the <b>Python</b>{" "}
            source. A partial or wrong translation is worse than a clear
            refusal, so the conversion is fail-fast and this list is enforced by
            tests:
          </p>
          <ul className="import-reject-list">
            {REJECTED.map((item) => (
              <li key={item}>{item}</li>
            ))}
          </ul>
        </section>

        <section id="cli" className="doc-section">
          <h2>
            <span>06</span>Conversion on demand: mz import
          </h2>
          <p>
            Beyond the automatic conversion at run time, you can convert a
            foreign source to a reviewable Mozhi file — read it, edit it, commit
            it:
          </p>
          <CodeBlock
            title="Convert, then run the result"
            code={
              "mz import modules/math.py --to mz -o math_converted.mz\nmz run math_converted.mz"
            }
          />
          <p>
            The emitted file starts with a header naming the frontend and its
            version, so a converted module is always traceable to the tool that
            produced it. See{" "}
            <Link href="/docs/cli/">the mz developer guide</Link> for the
            command’s place in the whole CLI.
          </p>
        </section>

        <section id="milestone" className="doc-section">
          <h2>
            <span>07</span>The first milestone — verified end to end
          </h2>
          <p>
            The milestone program imports a real Python file, calls three of its
            functions, and prints their results:
          </p>
          <CodeBlock
            title="modules/math.py — ordinary Python"
            language="mozhi"
            code={
              "def add(a, b):\n    return a + b\n\ndef square(x):\n    return x * x\n\ndef fib(n):\n    if n < 2:\n        return n\n    a = 0\n    b = 1\n    for i in range(2, n + 1):\n        t = a + b\n        a = b\n        b = t\n    return b"
            }
          />
          <CodeBlock
            title="app.mz — the Mozhi host program"
            language="mozhi"
            code={
              'import python "modules/math.py" as math\n\necho(math.add(20, 22))       # 42\necho(math.square(7))         # 49\necho(math.fib(10))           # 55'
            }
          />
          <div className="expected-output">
            <span>
              <Terminal size={13} />
              Expected output
            </span>
            <pre>{"42\n49\n55"}</pre>
          </div>
          <p>
            The integration test runs this program under{" "}
            <code>env -i PATH=/nonexistent</code> — no Python, no shell tools on
            the receiving computer — and it still prints <code>42 49 55</code>.
            Packaging the result through the MZX 2.0 toolchain (
            <code>build --format mzx</code> → <code>inspect</code> →{" "}
            <code>verify</code> → portable run) is wired in the same test and
            runs whenever the native compiler CLI is present.
          </p>
          <p>
            Try the host program in the{" "}
            <Link href="/playground/">playground</Link>: the browser evaluator
            reports <code>MZFR001</code> for the import line (conversion needs
            your computer) and shows the real CLI’s output as the reference.
          </p>
        </section>

        <section id="diagnostics" className="doc-section">
          <h2>
            <span>08</span>Diagnostics you can grep
          </h2>
          <div className="doc-table-wrap">
            <table className="doc-table">
              <thead>
                <tr>
                  <th>Code</th>
                  <th>Meaning</th>
                </tr>
              </thead>
              <tbody>
                {DIAGNOSTICS.map(([code, meaning]) => (
                  <tr key={code}>
                    <td>
                      <code>{code}</code>
                    </td>
                    <td>{meaning}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </section>

        <section id="security" className="doc-section">
          <h2>
            <span>09</span>Security model
          </h2>
          <p>
            Imported source is <b>untrusted input</b> and is treated that way
            end to end:
          </p>
          <div className="profile-list">
            <div>
              <ShieldCheck size={19} />
              <h3>Parsed, never executed</h3>
              <p>
                Conversion runs in-process with no subprocess, no network, no
                shell — and the original source is never executed during
                conversion.
              </p>
            </div>
            <div>
              <ShieldCheck size={19} />
              <h3>Hard resource limits</h3>
              <p>
                512 KiB source size, 200 000 tokens, nesting depth 100,
                indentation depth 128 — all reported as <code>PYFR003</code>,
                mirroring the runtime’s fuel and depth protections.
              </p>
            </div>
            <div>
              <ShieldCheck size={19} />
              <h3>Paths that stay put</h3>
              <p>
                Relative paths only: no absolute paths, no <code>..</code>{" "}
                traversal, no backslashes. Violations are <code>IMPORT004</code>
                .
              </p>
            </div>
            <div>
              <ShieldCheck size={19} />
              <h3>Re-validated on load</h3>
              <p>
                The converted text is re-parsed by the Mozhi parser before
                anything runs, so the generated source is checked by the same
                front door as handwritten code. Package integrity remains owned
                by the MZX 2.0 toolchain.
              </p>
            </div>
          </div>
        </section>

        <section id="status" className="doc-section">
          <h2>
            <span>10</span>Status and roadmap, mapped to reality
          </h2>
          <div className="doc-table-wrap">
            <table className="doc-table">
              <thead>
                <tr>
                  <th>Phase</th>
                  <th>Scope</th>
                  <th>Status</th>
                </tr>
              </thead>
              <tbody>
                <tr>
                  <td>Foundation</td>
                  <td>Grammar, formats documented, specs</td>
                  <td>
                    <span className="tag tag-green">DONE</span> this release
                  </td>
                </tr>
                <tr>
                  <td>Python frontend</td>
                  <td>Subset conversion, diagnostics, execution, tests</td>
                  <td>
                    <span className="tag tag-green">DONE</span> frontend v0.1
                  </td>
                </tr>
                <tr>
                  <td>Package manager</td>
                  <td>
                    <code>mz pkg install &lt;frontend&gt;</code>, lockfiles
                  </td>
                  <td>planned</td>
                </tr>
                <tr>
                  <td>JavaScript / TypeScript</td>
                  <td>frontends</td>
                  <td>planned (grammar reserved)</td>
                </tr>
                <tr>
                  <td>C, C++, Rust, Go, Java</td>
                  <td>frontends with explicit ABI/wrappers</td>
                  <td>planned (grammar reserved)</td>
                </tr>
                <tr>
                  <td>Foreign-module ABI</td>
                  <td>
                    <code>mz-abi-v1</code>, C adapter first
                  </td>
                  <td>proposed — a different mechanism from source import</td>
                </tr>
                <tr>
                  <td>Standalone build of imports</td>
                  <td>
                    <code>--format bin</code> for imported sources
                  </td>
                  <td>not implemented</td>
                </tr>
                <tr>
                  <td>WASM</td>
                  <td>
                    <code>--target wasm32-wasi</code>
                  </td>
                  <td>not implemented</td>
                </tr>
              </tbody>
            </table>
          </div>
          <p>
            The distinction matters: source-level import converts code ahead of
            time, while the proposed foreign ABI would call into compiled
            modules at run time. They are separate contracts and will land
            separately.
          </p>
        </section>

        <section id="next" className="doc-section">
          <h2>Keep the boundaries sharp.</h2>
          <div className="doc-next-links">
            <Link href="/docs/language/">
              <Code2 size={20} />
              <div>
                <strong>The language guide</strong>
                <p>What the imported code is converted into.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/docs/cli/">
              <Terminal size={20} />
              <div>
                <strong>The mz developer guide</strong>
                <p>Where mz import fits in the full CLI.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/roadmap/">
              <BookOpen size={20} />
              <div>
                <strong>The roadmap</strong>
                <p>Phases, not promised dates.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
          </div>
        </section>
        <div className="doc-bottom">
          <span>Implemented subsets are promises kept. The rest says so.</span>
          <Link href="/futures/">
            Language futures
            <ArrowRight size={12} />
          </Link>
        </div>
      </article>
    </div>
  );
}
