import type { Metadata } from "next";
import Link from "next/link";
import { ArrowRight, Info, Terminal } from "lucide-react";
import { CodeBlock, ExampleWindow } from "@/components/ui";

export const metadata: Metadata = {
  title: "Example explorer",
  description:
    "Explore Mozhi scalar examples and their expected output. Copy the source and run it with the real CLI.",
};
export default function Playground() {
  return (
    <div className="container explorer-page">
      <div className="page-heading">
        <span className="kicker">
          <span />A LITTLE ROOM TO EXPLORE
        </span>
        <h1>
          Small programs.
          <br />
          <span>Big first steps.</span>
        </h1>
        <p>
          Pick an example. Follow the code. See what to expect.
          <br />
          Then make it your own with the Mozhi CLI.
        </p>
      </div>
      <div className="explorer-layout">
        <div>
          <div className="explorer-label">
            <span>
              <Terminal size={14} />
              The example explorer
            </span>
            <span className="tag tag-green">NATIVE SCALAR</span>
          </div>
          <ExampleWindow large />
        </div>
        <aside className="explorer-aside">
          <span className="kicker">BEFORE YOU BEGIN</span>
          <h2>
            A window into
            <br />
            the language.
          </h2>
          <p>
            These read-only examples show reference output. They don’t compile
            or execute in your browser.
          </p>
          <div className="callout">
            <Info size={17} />
            <div>
              <strong>No pretend runtime.</strong>
              <p>
                Browser/WASM execution is on the roadmap. This explorer never
                sends your code to a server.
              </p>
            </div>
          </div>
          <h3>Try it for real</h3>
          <p>
            Copy the source, save it as <code>hello.mz</code>, and run:
          </p>
          <CodeBlock code="mz run hello.mz" />
          <Link href="/docs/" className="text-link">
            Set up your CLI
            <ArrowRight size={15} />
          </Link>
        </aside>
      </div>
      <div className="explorer-bottom">
        <span>Curious about packages, stdin or standalone builds?</span>
        <Link href="/docs/#packages">
          Keep exploring the docs
          <ArrowRight size={15} />
        </Link>
      </div>
    </div>
  );
}
