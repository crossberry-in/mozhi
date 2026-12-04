import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  BookOpen,
  ChevronRight,
  CircleAlert,
  FlaskConical,
  Info,
  Play,
  Terminal,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";
import {
  playgroundCategories,
  playgroundExamples,
  type ExampleCategory,
} from "@/lib/content";

export const metadata: Metadata = {
  title: "Language guide — Mozhi by example",
  description:
    "The complete categorized Mozhi guide: variables, printing, functions, control flow, strings, arrays, maps, math and imports — every example verified against the real CLI.",
};

const INTRO: Record<ExampleCategory, { title: string; text: React.ReactNode }> =
  {
    "Start here": {
      title: "Start here",
      text: (
        <>
          Two programs that need nothing but a file and one command. Read them
          top to bottom — every line does something visible.
        </>
      ),
    },
    Variables: {
      title: "Variables",
      text: (
        <>
          <code>let</code> declares a value that can change; <code>const</code>{" "}
          declares one that is meant to stay put. There are no type annotations
          to write: numbers, floats, strings, booleans and null are inferred,
          and <code>typeof()</code> tells you what you are holding. Integers are
          64-bit and exact — <code>9007199254740992 + 1</code> really is{" "}
          <code>9007199254740993</code>.
        </>
      ),
    },
    "Print & output": {
      title: "Print & output",
      text: (
        <>
          <code>echo</code> (and its alias <code>print</code>) writes values to
          stdout. Pass several values and they print space-separated; arrays and
          maps print in a readable form. Numbers keep their type: whole floats
          show a <code>.0</code>, integers stay bare.
        </>
      ),
    },
    Functions: {
      title: "Functions",
      text: (
        <>
          <code>fn</code> declares a function, <code>return</code> hands back
          one value, and parameters can carry defaults. Recursion works and is
          bounded by the runtime’s depth protection, so runaway recursion fails
          with a diagnostic instead of a crash.
        </>
      ),
    },
    "Control flow": {
      title: "Control flow",
      text: (
        <>
          Conditions are booleans, and the keywords read the way the code
          executes: <code>if</code> / <code>else if</code> / <code>else</code>,{" "}
          <code>while</code>, and two <code>for</code> forms — a counting form
          with init / condition / step, and <code>for-in</code> over arrays and
          map keys. <code>break</code> and <code>continue</code> work in every
          loop.
        </>
      ),
    },
    Strings: {
      title: "Strings",
      text: (
        <>
          Strings carry methods you call with a dot: <code>upper</code>,{" "}
          <code>lower</code>, <code>trim</code>, <code>contains</code>,{" "}
          <code>replace</code>, <code>split</code>, <code>slice</code>,{" "}
          <code>index</code> and <code>len</code>. Use <code>+</code> to
          concatenate two strings, <code>string()</code> to convert a number,
          and <code>join()</code> to glue an array together.
        </>
      ),
    },
    "Arrays & maps": {
      title: "Arrays & maps",
      text: (
        <>
          Arrays are ordered and index from zero; <code>push()</code> appends
          and <code>pop()</code> takes the last item back. Maps map keys to
          values, keep their insertion order, and can be read two ways —{" "}
          <code>m[&quot;key&quot;]</code> or <code>m.key</code>. A missing key
          gives <code>null</code>, not an error.
        </>
      ),
    },
    Math: {
      title: "Math",
      text: (
        <>
          The everyday helpers need no import. For the fuller toolbox,{" "}
          <code>import math</code> brings constants and functions like{" "}
          <code>sum</code>, <code>average</code> and <code>safe_div</code>. One
          honest quirk: <code>/</code> between two integers truncates — write{" "}
          <code>7.0 / 2</code> when you want <code>3.5</code>.
        </>
      ),
    },
    Import: {
      title: "Import",
      text: (
        <>
          <code>import</code> is how one Mozhi program reaches beyond its own
          file: native modules like <code>math</code>, and — since the first
          language-import milestone — real Python source files, converted by the{" "}
          <code>python</code> frontend and executed by the Mozhi runtime with{" "}
          <b>no Python installed</b> on the receiving computer. The full
          grammar, subset and security model live in the{" "}
          <Link href="/docs/import/">Import features guide</Link>.
        </>
      ),
    },
  };

export default function LanguageGuide() {
  return (
    <div className="container docs-layout">
      <aside className="docs-sidebar">
        <Link href="/docs/language/" className="sidebar-title">
          <BookOpen size={17} />
          Language guide
        </Link>
        <div className="sidebar-group">
          <span>CATEGORIES</span>
          {playgroundCategories.map((cat) => (
            <a href={`#${slug(cat)}`} key={cat}>
              {cat}
            </a>
          ))}
        </div>
        <Link className="sidebar-reference" href="/playground/">
          Run these in the playground
          <ArrowRight size={13} />
        </Link>
        <div className="sidebar-tip">
          <Info size={17} />
          <strong>Every output is real.</strong>
          <p>
            Each example runs against the interpreter CLI, and the site’s parity
            test keeps the browser playground in lock-step with it.
          </p>
        </div>
      </aside>
      <article className="docs-article">
        <div className="breadcrumbs">
          <BookOpen size={12} />
          <span>Documentation</span>
          <ChevronRight size={12} />
          <span>Language guide</span>
        </div>
        <header className="doc-intro">
          <span className="kicker">
            <span />
            LEARN BY READING WHAT ACTUALLY RUNS
          </span>
          <h1>Mozhi, by example.</h1>
          <p>
            One page, every core idea, in the order you’d meet them. Every
            example below was executed by the real interpreter CLI, and the
            output shown is its genuine stdout — not a mock-up.
          </p>
        </header>
        <div className="callout">
          <Info size={18} />
          <div>
            <strong>Which profile is this?</strong>
            <p>
              These examples use the full-language interpreter CLI (3.11.x). The
              experimental native 3.12 CLI runs a deliberately smaller scalar
              subset — no arrays, maps or string methods — described in{" "}
              <Link href="/docs/#profiles">Choose your CLI</Link>. Nothing on
              this page invents syntax: if it is shown here, it runs.
            </p>
          </div>
        </div>
        {playgroundCategories.map((cat, index) => {
          const items = playgroundExamples.filter((e) => e.category === cat);
          if (items.length === 0) return null;
          return (
            <section id={slug(cat)} className="doc-section" key={cat}>
              <h2>
                <span>{String(index + 1).padStart(2, "0")}</span>
                {INTRO[cat].title}
              </h2>
              <p>{INTRO[cat].text}</p>
              {items.map((ex) => (
                <div className="guide-example" key={ex.id}>
                  <div className="guide-example-head">
                    <span className="tag">{ex.file}</span>
                    <span className="guide-example-desc">{ex.description}</span>
                  </div>
                  <CodeBlock title={ex.file} language="mozhi" code={ex.code} />
                  <div className="expected-output">
                    <span>
                      <Terminal size={13} />
                      Expected output{ex.browserError ? " (real CLI)" : ""}
                    </span>
                    <pre>{ex.output}</pre>
                  </div>
                  {ex.browserError && (
                    <div className="callout callout-warm">
                      <CircleAlert size={18} />
                      <div>
                        <strong>Runs on your computer, not in a tab</strong>
                        <p>
                          This example imports foreign source. The browser
                          playground reports <code>{ex.browserError}</code> for
                          it honestly; the output above comes from the real CLI,
                          where the python frontend does the conversion.
                        </p>
                      </div>
                    </div>
                  )}
                  {ex.note && <p className="guide-note">{ex.note}</p>}
                  <Link className="text-link" href="/playground/">
                    <Play size={13} />
                    Run this in the playground
                    <ArrowRight size={13} />
                  </Link>
                </div>
              ))}
            </section>
          );
        })}
        <section id="diagnostics" className="doc-section">
          <h2>
            <span>
              {String(playgroundCategories.length + 1).padStart(2, "0")}
            </span>
            When something goes wrong
          </h2>
          <p>
            Mistakes come back as structured diagnostics with a stable code and
            a pointer into your source — the same shape the browser playground
            prints. The ones you will meet first:
          </p>
          <div className="profile-list">
            <div>
              <span className="tag">NAME001</span>
              <h3>Undefined variable</h3>
              <p>
                A name was read before it was declared. Fix:{" "}
                <code>let name = ...</code> first.
              </p>
            </div>
            <div>
              <span className="tag">RUNTIME001</span>
              <h3>Type mismatch</h3>
              <p>
                Mozhi does not guess: <code>&quot;a&quot; + 5</code> is an
                error, not a silent conversion. Use <code>string(5)</code>.
              </p>
            </div>
            <div>
              <span className="tag">RUNTIME002</span>
              <h3>Division by zero</h3>
              <p>
                Integers and floats both refuse it.{" "}
                <code>math.safe_div(a, b)</code> returns null instead of
                failing.
              </p>
            </div>
            <div>
              <span className="tag">RUNTIME003</span>
              <h3>Index out of range</h3>
              <p>
                Array and string indexes are bounds-checked. Check{" "}
                <code>len()</code> first.
              </p>
            </div>
            <div>
              <span className="tag">PARSE005</span>
              <h3>Unexpected end of input</h3>
              <p>
                A statement ended mid-expression — usually a missing value or an
                unclosed bracket.
              </p>
            </div>
          </div>
        </section>
        <section id="next" className="doc-section">
          <h2>Keep going.</h2>
          <div className="doc-next-links">
            <Link href="/playground/">
              <Play size={20} />
              <div>
                <strong>The playground</strong>
                <p>Type and run every example above in real time.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/docs/import/">
              <FlaskConical size={20} />
              <div>
                <strong>Import features guide</strong>
                <p>
                  The language-import grammar, the python subset and its
                  guarantees.
                </p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/docs/cli/">
              <Terminal size={20} />
              <div>
                <strong>The mz developer guide</strong>
                <p>Every command the CLI accepts, with honest profile notes.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
          </div>
        </section>
        <div className="doc-bottom">
          <span>Categorized documentation for the Mozhi language.</span>
          <Link href="/docs/">
            Back to documentation
            <ArrowRight size={12} />
          </Link>
        </div>
      </article>
    </div>
  );
}

function slug(cat: string): string {
  return cat
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, "-")
    .replace(/(^-|-$)/g, "");
}
