"use client";

import { useEffect, useRef, useState } from "react";
import type { ReactNode } from "react";
import { Check, ChevronDown, Copy, Terminal } from "lucide-react";
import { examples } from "@/lib/content";

export function CopyButton({
  text,
  label = "Copy code",
}: {
  text: string;
  label?: string;
}) {
  const [copied, setCopied] = useState(false);
  const [error, setError] = useState(false);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  useEffect(
    () => () => {
      if (timer.current) clearTimeout(timer.current);
    },
    [],
  );
  async function copy() {
    try {
      await navigator.clipboard.writeText(text);
      setCopied(true);
      setError(false);
      if (timer.current) clearTimeout(timer.current);
      timer.current = setTimeout(() => setCopied(false), 2200);
    } catch {
      setError(true);
    }
  }
  return (
    <span className="copy-wrap">
      <button
        className="copy-button"
        onClick={copy}
        aria-label={copied ? "Copied" : label}
        title={label}
      >
        {copied ? <Check size={15} /> : <Copy size={15} />}
      </button>
      <span className="sr-only" role="status">
        {copied
          ? "Copied to clipboard"
          : error
            ? "Copy unavailable. Select and copy the text manually."
            : ""}
      </span>
      {error && <span className="copy-error">Select text to copy</span>}
    </span>
  );
}

const HIGHLIGHT_KEYWORDS = new Set([
  "let",
  "const",
  "fn",
  "return",
  "while",
  "for",
  "in",
  "break",
  "continue",
  "import",
  "as",
  "if",
  "else",
  "true",
  "false",
  "null",
  "and",
  "or",
  "not",
]);
const HIGHLIGHT_BUILTINS = new Set([
  "echo",
  "print",
  "len",
  "push",
  "pop",
  "typeof",
  "int",
  "float",
  "string",
  "char",
  "ord",
  "join",
  "slice",
  "index",
  "sqrt",
  "abs",
  "floor",
  "ceil",
  "round",
  "min",
  "max",
  "clamp",
  "sin",
  "cos",
  "tan",
  "asin",
  "acos",
  "atan",
  "pow",
  "exp",
  "log",
  "ln",
  "assert",
  "assert_eq",
  "fail",
  "math",
  "python",
]);

const HIGHLIGHT_RE =
  /("(?:[^"\\]|\\.)*"|#[^\n]*|\/\/[^\n]*|\b\d+(?:\.\d+)?\b|\b[A-Za-z_][A-Za-z0-9_]*\b)/g;

export function Highlight({ code }: { code: string }) {
  const tokens = code.split(HIGHLIGHT_RE);
  return (
    <>
      {tokens.map((part, index) => {
        let cls = "";
        if (part.startsWith('"')) cls = "syn-string";
        else if (part.startsWith("#") || part.startsWith("//"))
          cls = "syn-comment";
        else if (HIGHLIGHT_KEYWORDS.has(part)) cls = "syn-keyword";
        else if (/^\d/.test(part)) cls = "syn-number";
        else if (HIGHLIGHT_BUILTINS.has(part)) cls = "syn-function";
        return (
          <span className={cls || undefined} key={index}>
            {part}
          </span>
        );
      })}
    </>
  );
}

export function CodeBlock({
  code,
  title = "Terminal",
  language = "shell",
}: {
  code: string;
  title?: string;
  language?: "shell" | "mozhi";
}) {
  return (
    <div className="doc-code">
      <div className="doc-code-top">
        <span>
          <Terminal size={13} />
          {title}
        </span>
        <CopyButton text={code} />
      </div>
      <pre tabIndex={0} aria-label={`${title} snippet`}>
        <code>{language === "mozhi" ? <Highlight code={code} /> : code}</code>
      </pre>
    </div>
  );
}

export function InstallCommand() {
  const [mode, setMode] = useState<"npm" | "native">("npm");
  const code =
    mode === "npm"
      ? "npm install -g @crossberryweb/mozhi@3.10.0"
      : "mz --version";
  return (
    <div className="install-widget">
      <div className="install-tabs" aria-label="Choose installation profile">
        <button aria-pressed={mode === "npm"} onClick={() => setMode("npm")}>
          npm <span>3.10</span>
        </button>
        <button
          aria-pressed={mode === "native"}
          onClick={() => setMode("native")}
        >
          Native <span>3.12 native</span>
        </button>
      </div>
      <div className="install-command">
        <span className="prompt">$</span>
        <code>{code}</code>
        <CopyButton text={code} label="Copy install command" />
      </div>
      <p>
        {mode === "npm"
          ? "Node.js 22+ · Published full-language CLI"
          : "Check your CLI · Experimental native 3.12 binaries are available at /install"}
      </p>
    </div>
  );
}

export function ExampleWindow({ large = false }: { large?: boolean }) {
  const [selected, setSelected] = useState(large ? 0 : 1);
  const [revealed, setRevealed] = useState(!large);
  const example = examples[selected];
  return (
    <div className={`example-window ${large ? "example-large" : ""}`}>
      <div className="window-toolbar">
        <div className="window-dots" aria-hidden="true">
          <i />
          <i />
          <i />
        </div>
        <span className="window-project">my-first-mozhi</span>
        <span className="window-language">.mz</span>
      </div>
      <div className="window-tabs" aria-label="Code examples">
        {examples.map((item, index) => (
          <button
            key={item.id}
            aria-pressed={selected === index}
            onClick={() => {
              setSelected(index);
              setRevealed(!large);
            }}
          >
            {item.file}
            <span className="tab-dot" />
          </button>
        ))}
      </div>
      <div className="editor-body">
        <div className="editor-lines" aria-hidden="true">
          {example.code.split("\n").map((_, i) => (
            <span key={i}>{i + 1}</span>
          ))}
        </div>
        <pre>
          <code>
            <Highlight code={example.code} />
          </code>
        </pre>
        <CopyButton text={example.code} />
      </div>
      {large && (
        <div className="example-controls">
          <span>
            <span className="status-dot" />
            Native scalar syntax
          </span>
          <button
            className="button button-green button-small"
            onClick={() => setRevealed(true)}
            disabled={revealed}
          >
            {revealed ? <Check size={14} /> : <Terminal size={14} />}
            {revealed ? "Output shown" : "Show expected output"}
          </button>
        </div>
      )}
      <div className="window-output">
        <div className="output-heading">
          <span>
            <Terminal size={13} />
            {large ? "Reference output" : "Expected output"}
          </span>
          <span>{large ? "Not browser execution" : "scalar profile"}</span>
        </div>
        <pre aria-live="polite">
          {revealed
            ? example.output
            : "Choose an example, then show its expected output."}
        </pre>
      </div>
      <div className="window-status">
        <span>UTF-8</span>
        <span>Spaces: 4</span>
        <span>
          <span className="status-dot" />
          Mozhi
        </span>
      </div>
      {large && (
        <p className="example-footnote">
          {example.note} This is a read-only example explorer, not a compiler or
          sandbox. Run the copied source with the real Mozhi CLI.
        </p>
      )}
    </div>
  );
}

export function Faq({
  items,
}: {
  items: { question: string; answer: ReactNode }[];
}) {
  return (
    <div className="faq-list">
      {items.map((item) => (
        <details key={item.question}>
          <summary>
            {item.question}
            <ChevronDown size={18} />
          </summary>
          <div className="faq-answer">{item.answer}</div>
        </details>
      ))}
    </div>
  );
}
