"use client";

import Link from "next/link";
import { usePathname } from "next/navigation";
import { useEffect, useRef, useState } from "react";
import {
  ArrowRight,
  BookOpen,
  ShieldCheck,
  ArrowUpRight,
  Command,
  Menu,
  Search,
  X,
} from "lucide-react";
import { copyright, docEntries, productStatus } from "@/lib/content";

export function Brand({ footer = false }: { footer?: boolean }) {
  return (
    <Link
      href="/"
      className={`brand ${footer ? "footer-brand" : ""}`}
      aria-label="Mozhi home"
    >
      <img src="/brand/mozhi-logo.png" alt="" width="38" height="38" />
      <span>
        mozhi<span className="brand-period">.</span>
      </span>
    </Link>
  );
}

export function Header() {
  const path = usePathname();
  const [menu, setMenu] = useState(false);
  const [searchOpen, setSearchOpen] = useState(false);
  const [query, setQuery] = useState("");
  const dialog = useRef<HTMLDialogElement>(null);
  const input = useRef<HTMLInputElement>(null);
  const searchTrigger = useRef<HTMLButtonElement>(null);
  const links = [
    { title: "Install", href: "/install" },
    { title: "Docs", href: "/docs/" },
    { title: "Playground", href: "/playground/" },
    { title: "Futures", href: "/futures/" },
    { title: "Roadmap", href: "/roadmap/" },
  ];
  useEffect(() => {
    function onKey(event: KeyboardEvent) {
      if ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === "k") {
        event.preventDefault();
        setSearchOpen((value) => !value);
      }
      if (event.key === "Escape") setMenu(false);
    }
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);
  useEffect(() => {
    if (searchOpen) {
      dialog.current?.showModal();
      input.current?.focus();
    } else if (dialog.current?.open) {
      dialog.current.close();
      searchTrigger.current?.focus();
    }
  }, [searchOpen]);
  useEffect(() => {
    document.body.style.overflow = menu ? "hidden" : "";
    return () => {
      document.body.style.overflow = "";
    };
  }, [menu]);
  const results = docEntries.filter((item) =>
    `${item.title} ${item.description} ${item.category}`
      .toLowerCase()
      .includes(query.toLowerCase().trim()),
  );
  function close() {
    setMenu(false);
    setSearchOpen(false);
  }
  return (
    <>
      <div className="announcement">
        <span className="announcement-tag">IN DEVELOPMENT</span>
        <Link href="/releases/">
          Meet the 3.12 package core{" "}
          <span className="announcement-desktop">
            — a step toward universal builds
          </span>
          <ArrowRight size={13} />
        </Link>
      </div>
      <header className="header">
        <div className="header-inner">
          <Brand />
          <nav className="desktop-nav" aria-label="Main navigation">
            {links.map((link) => (
              <Link
                key={link.title}
                href={link.href}
                className={path === link.href ? "active" : ""}
              >
                {link.title}
              </Link>
            ))}
          </nav>
          <div className="header-actions">
            <button
              ref={searchTrigger}
              className="search-trigger"
              onClick={() => setSearchOpen(true)}
              aria-label="Search documentation"
            >
              <Search size={15} />
              <span>Search docs</span>
              <kbd>
                <Command size={10} />K
              </kbd>
            </button>
            <Link
              className="header-docs-link"
              href="/docs/"
              aria-label="Mozhi documentation"
            >
              <BookOpen size={20} />
            </Link>
            <button
              className="mobile-toggle"
              onClick={() => setMenu(!menu)}
              aria-label={menu ? "Close menu" : "Open menu"}
              aria-expanded={menu}
            >
              {menu ? <X size={22} /> : <Menu size={22} />}
            </button>
          </div>
        </div>
        {menu && (
          <nav className="mobile-menu" aria-label="Mobile navigation">
            {links.map((link) => (
              <Link href={link.href} key={link.title} onClick={close}>
                {link.title}
                <ArrowUpRight size={16} />
              </Link>
            ))}
            <Link href="/releases/" onClick={close}>
              Releases
              <ArrowUpRight size={16} />
            </Link>
          </nav>
        )}
      </header>
      <dialog
        className="search-dialog"
        ref={dialog}
        onCancel={() => setSearchOpen(false)}
        onClose={() => setSearchOpen(false)}
        onClick={(event) => {
          if (event.target === event.currentTarget) setSearchOpen(false);
        }}
        aria-label="Search documentation"
      >
        <div className="search-input-row">
          <Search size={20} />
          <input
            ref={input}
            value={query}
            onChange={(event) => setQuery(event.target.value)}
            placeholder="What would you like to build?"
            aria-label="Search documentation"
          />
          <button
            onClick={() => setSearchOpen(false)}
            aria-label="Close search"
          >
            <X size={18} />
          </button>
        </div>
        <div className="search-results">
          <span className="search-label">
            {query ? `${results.length} matching topics` : "EXPLORE THE DOCS"}
          </span>
          {results.length ? (
            results.map((item) => (
              <Link href={item.href} key={item.title} onClick={close}>
                <div>
                  <span>{item.category}</span>
                  <strong>{item.title}</strong>
                  <p>{item.description}</p>
                </div>
                <ArrowUpRight size={17} />
              </Link>
            ))
          ) : (
            <p className="search-empty">
              No topics found. Try “packages”, “functions” or “install”.
            </p>
          )}
        </div>
        <div className="search-bottom">
          Searches the bundled site documentation.<kbd>esc to close</kbd>
        </div>
      </dialog>
    </>
  );
}

export function Footer() {
  return (
    <footer className="footer">
      <div className="container footer-main">
        <div className="footer-about">
          <Brand footer />
          <p>
            A language to make things.
            <br />
            Built with intention.
          </p>
          <div className="footer-social">
            <ShieldCheck size={19} />
            <span>{productStatus}</span>
          </div>
        </div>
        <div className="footer-column">
          <h3>Learn</h3>
          <Link href="/docs/">Documentation</Link>
          <Link href="/docs/language/">Language guide</Link>
          <Link href="/docs/cli/">The mz guide</Link>
          <Link href="/docs/import/">Import guide</Link>
          <Link href="/playground/">Playground</Link>
          <Link href="/futures/">Language futures</Link>
        </div>
        <div className="footer-column">
          <h3>Project</h3>
          <Link href="/roadmap/">Roadmap</Link>
          <Link href="/releases/">Release status</Link>
          <Link href="/legal/">Software terms</Link>
        </div>
        <div className="footer-column">
          <h3>Keep exploring</h3>
          <Link href="/install">Installation guide</Link>
          <Link href="/docs/#compiler">Compiler &amp; interpreter</Link>
          <Link href="/docs/#packages">MZX documentation</Link>
        </div>
      </div>
      <div className="container footer-bottom">
        <span>{copyright}</span>
        <span>
          <span className="status-dot" />
          Closed-source language<span className="footer-divider">/</span>
          <span lang="ta">மொழி</span>
        </span>
      </div>
    </footer>
  );
}
