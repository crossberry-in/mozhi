import type { Metadata } from "next";
import Link from "next/link";
import { ArrowRight, Info, Terminal } from "lucide-react";
import { CodeBlock, ExampleWindow } from "@/components/ui";
import { Playground } from "@/components/playground";

export const metadata: Metadata = {
  title: "Playground — write and run Mozhi in your browser",
  description:
    "Type Mozhi code and run it in real time. An in-browser evaluator of the documented interpreter-language subset, plus the read-only example explorer.",
};
export default function PlaygroundPage() {
  return (
    <div className="container explorer-page">
      <div className="page-heading">
        <span className="kicker">
          <span />A LITTLE ROOM TO EXPLORE
        </span>
        <h1>
          Type it. Run it.
          <br />
          <span>Right here, right now.</span>
        </h1>
        <p>
          The playground below executes your code in real time — in your
          browser, with nothing sent to a server.
          <br />
          Pick a categorized example or start from a blank idea.
        </p>
      </div>

      <Playground />

      <div className="pg-divider" />

      <div className="explorer-layout">
        <div>
          <div className="explorer-label">
            <span>
              <Terminal size={14} />
              The example explorer
            </span>
            <span className="tag tag-green">REFERENCE OUTPUT</span>
          </div>
          <ExampleWindow large />
        </div>
        <aside className="explorer-aside">
          <span className="kicker">HOW THE PLAYGROUND WORKS</span>
          <h2>
            Real execution,
            <br />
            honest boundaries.
          </h2>
          <p>
            The editor above runs your code through a faithful in-browser
            evaluator of the documented interpreter-language subset: variables,
            functions, loops, strings, arrays, maps, the math module and
            categorized examples all produce the same output as the real CLI.
          </p>
          <div className="callout">
            <Info size={17} />
            <div>
              <strong>No server, no pretend runtime.</strong>
              <p>
                Your code never leaves the tab. What a browser tab cannot do —
                foreign-language imports, files, sockets, web APIs — fails with
                the same diagnostic codes the real CLI uses, instead of faking
                success.
              </p>
            </div>
          </div>
          <h3>Take it further on your computer</h3>
          <p>
            Save a playground program as <code>hello.mz</code> and run it with
            the real interpreter:
          </p>
          <CodeBlock code="mz run hello.mz" />
          <Link href="/docs/cli/" className="text-link">
            Read the full mz guide
            <ArrowRight size={15} />
          </Link>
        </aside>
      </div>
      <div className="explorer-bottom">
        <span>Curious about packages, imports or standalone builds?</span>
        <Link href="/docs/#packages">
          Keep exploring the docs
          <ArrowRight size={15} />
        </Link>
      </div>
    </div>
  );
}
