"use client";

import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import {
  ChevronDown,
  CircleAlert,
  Play,
  RotateCcw,
  Terminal,
  Zap,
} from "lucide-react";
import { CopyButton, Highlight } from "@/components/ui";
import {
  playgroundCategories,
  playgroundExamples,
  type ExampleCategory,
} from "@/lib/content";
import { runMozhi } from "@/lib/mz-eval";

/*
 * Playground — real-time code input with in-browser execution.
 *
 * Honesty rules (matching the rest of the site):
 *  - Execution happens locally in your tab via lib/mz-eval.ts, a
 *    re-implementation of the documented interpreter-language subset.
 *    Its output matches the real CLI for every example shipped here
 *    (enforced by scripts/mz-eval-parity.test.mjs).
 *  - Nothing is sent to a server. No file, shell, network or foreign-
 *    frontend features are available in a tab; those constructs fail
 *    with the same diagnostic codes the real CLI uses.
 */

const MAX_OUTPUT_LINES = 400;

type RunState = {
  output: string[];
  truncated: boolean;
  error: null | {
    code: string;
    title: string;
    reason: string;
    line: number;
    col: number;
    hint?: string;
  };
  durationMs: number;
  steps: number;
};

export function Playground() {
  const [category, setCategory] = useState<ExampleCategory | "All">("All");
  const [activeId, setActiveId] = useState(playgroundExamples[0].id);
  const [code, setCode] = useState(playgroundExamples[0].code);
  const [dirty, setDirty] = useState(false);
  const [result, setResult] = useState<RunState | null>(null);
  const [autoRun, setAutoRun] = useState(true);
  const [open, setOpen] = useState(false);
  const textarea = useRef<HTMLTextAreaElement>(null);
  const highlight = useRef<HTMLPreElement>(null);
  const gutter = useRef<HTMLDivElement>(null);
  const debounce = useRef<ReturnType<typeof setTimeout> | null>(null);

  const visibleExamples = useMemo(
    () =>
      category === "All"
        ? playgroundExamples
        : playgroundExamples.filter((e) => e.category === category),
    [category],
  );
  const active =
    playgroundExamples.find((e) => e.id === activeId) ?? playgroundExamples[0];

  const execute = useCallback((src: string) => {
    const r = runMozhi(src, { maxOutput: MAX_OUTPUT_LINES });
    setResult(r);
  }, []);

  // Real-time: run as you type (debounced), plus Ctrl/Cmd+Enter any time.
  useEffect(() => {
    if (!autoRun) return;
    if (debounce.current) clearTimeout(debounce.current);
    debounce.current = setTimeout(() => execute(code), 250);
    return () => {
      if (debounce.current) clearTimeout(debounce.current);
    };
  }, [code, autoRun, execute]);

  // Run once on first paint so the output pane is never empty.
  useEffect(() => {
    execute(code);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  function pick(id: string) {
    const ex = playgroundExamples.find((e) => e.id === id);
    if (!ex) return;
    setActiveId(ex.id);
    setCode(ex.code);
    setDirty(false);
    setOpen(false);
  }

  function loadExample() {
    // Reset back to the selected reference example.
    setCode(active.code);
    setDirty(false);
  }

  function onKeyDown(event: React.KeyboardEvent<HTMLTextAreaElement>) {
    if ((event.metaKey || event.ctrlKey) && event.key === "Enter") {
      event.preventDefault();
      execute(code);
    }
    if (event.key === "Tab") {
      // Insert four spaces, like the examples use.
      event.preventDefault();
      const el = event.currentTarget;
      const start = el.selectionStart;
      const end = el.selectionEnd;
      const next = `${code.slice(0, start)}    ${code.slice(end)}`;
      setCode(next);
      setDirty(true);
      requestAnimationFrame(() => {
        el.selectionStart = el.selectionEnd = start + 4;
      });
    }
  }

  function syncScroll() {
    const el = textarea.current;
    if (!el) return;
    if (highlight.current) {
      highlight.current.scrollTop = el.scrollTop;
      highlight.current.scrollLeft = el.scrollLeft;
    }
    if (gutter.current) gutter.current.scrollTop = el.scrollTop;
  }

  const lineCount = code.split("\n").length;
  const hasError = result?.error != null;

  return (
    <div className="pg-shell">
      {/* Category + example pickers */}
      <div className="pg-pickers">
        <div className="pg-cats" role="tablist" aria-label="Example categories">
          {(["All", ...playgroundCategories] as const).map((cat) => (
            <button
              key={cat}
              role="tab"
              aria-selected={category === cat}
              className={`pg-cat ${category === cat ? "pg-cat-active" : ""}`}
              onClick={() => setCategory(cat)}
            >
              {cat}
            </button>
          ))}
        </div>
        <div className="pg-examples">
          <label className="pg-example-label" htmlFor="pg-example-select">
            Example
          </label>
          <div className="pg-select-wrap">
            <select
              id="pg-example-select"
              className="pg-select"
              value={activeId}
              onChange={(e) => pick(e.target.value)}
              aria-label="Choose an example"
            >
              {visibleExamples.map((ex) => (
                <option value={ex.id} key={ex.id}>
                  {ex.label} — {ex.file}
                </option>
              ))}
            </select>
            <ChevronDown size={15} aria-hidden="true" />
          </div>
          <button
            className="pg-cat pg-cat-more"
            onClick={() => setOpen(!open)}
            aria-expanded={open}
          >
            About this example
            <ChevronDown size={14} className={open ? "pg-flip" : ""} />
          </button>
        </div>
        {open && (
          <div className="pg-about">
            <p>
              <strong>{active.label}</strong> — {active.description}
            </p>
            {active.note && <p className="pg-about-note">{active.note}</p>}
            {active.browserError && (
              <p className="pg-about-note">
                <CircleAlert
                  size={13}
                  aria-hidden="true"
                  className="pg-inline-icon"
                />
                This example uses a foreign-language import. Conversion runs on
                your computer with the real CLI, so the browser evaluator
                reports <code>{active.browserError}</code> instead of pretending
                — the reference output below comes from the real CLI.
              </p>
            )}
          </div>
        )}
      </div>

      <div className="pg-grid">
        {/* Editor */}
        <div className="pg-editor">
          <div className="pg-editor-top">
            <span className="pg-editor-title">
              <span className="window-dots" aria-hidden="true">
                <i />
                <i />
                <i />
              </span>
              {active.file}
              {dirty && <span className="pg-dirty">edited</span>}
            </span>
            <span className="pg-editor-actions">
              <button
                className={`pg-toggle ${autoRun ? "pg-toggle-on" : ""}`}
                onClick={() => setAutoRun(!autoRun)}
                aria-pressed={autoRun}
                title="Run automatically as you type"
              >
                <Zap size={13} />
                Real-time {autoRun ? "on" : "off"}
              </button>
              <button
                className="pg-cat"
                onClick={loadExample}
                title="Restore the example"
              >
                <RotateCcw size={13} />
                Reset
              </button>
              <CopyButton text={code} label="Copy code" />
              <button className="pg-run" onClick={() => execute(code)}>
                <Play size={14} />
                Run
                <kbd>Ctrl</kbd>
                <kbd>↵</kbd>
              </button>
            </span>
          </div>
          <div className="pg-editor-body">
            <div className="pg-gutter" ref={gutter} aria-hidden="true">
              {Array.from({ length: lineCount }, (_, i) => (
                <span key={i}>{i + 1}</span>
              ))}
            </div>
            <div className="pg-code-area">
              <pre className="pg-highlight" ref={highlight} aria-hidden="true">
                <code>
                  <Highlight code={code} />
                  {"\n"}
                </code>
              </pre>
              <textarea
                ref={textarea}
                className="pg-input"
                value={code}
                spellCheck={false}
                autoCapitalize="off"
                autoCorrect="off"
                onChange={(e) => {
                  setCode(e.target.value);
                  setDirty(true);
                }}
                onKeyDown={onKeyDown}
                onScroll={syncScroll}
                aria-label="Mozhi code editor"
                rows={Math.min(Math.max(lineCount, 12), 28)}
              />
            </div>
          </div>
          <div className="pg-editor-foot">
            <span>{lineCount} lines</span>
            <span>UTF-8 · Spaces: 4</span>
            <span>
              <span className="status-dot" />
              runs in your browser
            </span>
          </div>
        </div>

        {/* Output */}
        <div className="pg-output-wrap">
          <div className={`pg-output ${hasError ? "pg-output-error" : ""}`}>
            <div className="pg-output-top">
              <span>
                <Terminal size={13} />
                Output
              </span>
              <span className="pg-output-meta">
                {result
                  ? `${result.output.length} line${result.output.length === 1 ? "" : "s"} · ${result.durationMs} ms · ${result.steps.toLocaleString()} steps`
                  : "…"}
              </span>
            </div>
            <pre className="pg-output-body" aria-live="polite" tabIndex={0}>
              {result && result.output.length > 0
                ? result.output.map((line, i) => (
                    <span className="pg-out-line" key={i}>
                      {line || " "}
                    </span>
                  ))
                : result
                  ? ""
                  : "Running…"}
            </pre>
            {result?.truncated && (
              <div className="pg-output-note">
                Output stopped at {MAX_OUTPUT_LINES} lines — the real CLI
                applies the same style of protection.
              </div>
            )}
          </div>
          {result?.error && (
            <div className="pg-error" role="alert">
              <div className="pg-error-head">
                <CircleAlert size={15} />
                error[{result.error.code}]: {result.error.title}
              </div>
              <div className="pg-error-body">
                {result.error.line > 0 && (
                  <div className="pg-error-loc">
                    {"-->"}
                    {` ${active.file}:${result.error.line}:${result.error.col}`}
                  </div>
                )}
                <div className="pg-error-reason">
                  reason: {result.error.reason}
                </div>
                {result.error.hint && (
                  <div className="pg-error-hint">help: {result.error.hint}</div>
                )}
                {result.error.line > 0 &&
                  code.split("\n")[result.error.line - 1] !== undefined && (
                    <pre className="pg-error-src">
                      <span className="pg-error-lineno">
                        {result.error.line}
                      </span>
                      {` | ${code.split("\n")[result.error.line - 1]}`}
                    </pre>
                  )}
              </div>
            </div>
          )}
          <p className="pg-honest">
            Executed locally by the site’s in-browser evaluator of the
            documented interpreter-language subset — nothing is sent to a
            server, and its output matches the real CLI for every example here.
            Host access, foreign imports and web APIs are not available in a
            tab, and the evaluator applies step and output limits the same way
            the real runtime does.
          </p>
        </div>
      </div>
    </div>
  );
}
