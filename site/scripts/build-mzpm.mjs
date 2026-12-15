#!/usr/bin/env node
// Assembles the mzpm Cloud static pages from fragments + shared chrome.
// Runs AFTER `next build` (needs the built CSS chunk hash) and writes to
// site/out/mzpm — exactly what the production deploy serves.
import { readFileSync, writeFileSync, mkdirSync, readdirSync } from "node:fs";
import { join, resolve, dirname } from "node:path";
import { fileURLToPath } from "node:url";

const htmlEscape = (s) =>
  s
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;")
    .replace(/'/g, "&#39;");

const HERE = dirname(fileURLToPath(import.meta.url));
const SITE = resolve(HERE, "..");
const FRAG = join(SITE, "mzpm-src", "fragments");
const OUT = join(SITE, "out", "mzpm");

const MENU_SVG =
  '<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M4 5h16"/><path d="M4 12h16"/><path d="M4 19h16"/></svg>';
const ARROW_SVG =
  '<svg xmlns="http://www.w3.org/2000/svg" width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M5 12h14"/><path d="m12 5 7 7-7 7"/></svg>';
const SHIELD_SVG =
  '<svg xmlns="http://www.w3.org/2000/svg" width="19" height="19" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.17 1.17 0 0 1 1.52 0C14.51 3.81 17 5 19 5a1 1 0 0 1 1 1z"/><path d="m9 12 2 2 4-4"/></svg>';

const HEADER = `<a class="skip-link" href="#main">Skip to content</a>
<header class="header"><div class="header-inner">
<a class="brand" aria-label="mzpm Cloud home" href="/mzpm/"><img src="/brand/mozhi-logo.png" alt="" width="38" height="38"/><span>mzpm<span class="brand-period"> cloud</span></span></a>
<nav class="desktop-nav" aria-label="mzpm navigation"><a href="/mzpm/packages">Packages</a><a href="/mzpm/search">Search</a><a href="/mzpm/publish">Publish</a><a href="/mzpm/docs">Docs</a><a href="/mzpm/api">API</a></nav>
<div class="header-actions"><a class="button button-dark" id="mzpm-auth-link" href="/mzpm/login">Sign in</a><button class="mobile-toggle" aria-label="Open menu" aria-expanded="false">${MENU_SVG}</button></div>
<nav class="mobile-menu" id="mzpm-mobile-menu" aria-label="mzpm mobile navigation">
<a href="/mzpm/packages">Packages ${ARROW_SVG}</a>
<a href="/mzpm/search">Search ${ARROW_SVG}</a>
<a href="/mzpm/publish">Publish ${ARROW_SVG}</a>
<a href="/mzpm/docs">Docs ${ARROW_SVG}</a>
<a href="/mzpm/api">API ${ARROW_SVG}</a>
<div class="mobile-menu-auth" id="mzpm-drawer-auth"><a href="/mzpm/login">Sign in</a><a href="/mzpm/register">Create account</a></div>
</nav>
</div></header>
<div class="mzpm-strip container">Official package registry for the <a href="/">Mozhi</a> language · registry URL <code>https://cbmozhi.netlify.app/mzpm/api</code></div>`;

const FOOTER = `<footer class="footer"><div class="container footer-main">
<div class="footer-about"><a class="brand footer-brand" href="/mzpm/"><img src="/brand/mozhi-logo.png" alt="" width="38" height="38"/><span>mzpm<span class="brand-period"> cloud</span></span></a><p>The official package registry<br/>for Mozhi.</p><div class="footer-social">${SHIELD_SVG}<span>Real registry. Real security. No mocks.</span></div></div>
<div class="footer-column"><h3>Registry</h3><a href="/mzpm/packages">All packages</a><a href="/mzpm/search">Search</a><a href="/mzpm/publish">Publish a package</a></div>
<div class="footer-column"><h3>Learn</h3><a href="/mzpm/docs">Documentation</a><a href="/mzpm/docs#manifest">Manifest reference</a><a href="/mzpm/api">Registry API</a><a href="/mzpm/docs#security">Security</a></div>
<div class="footer-column"><h3>Account</h3><a href="/mzpm/register">Create account</a><a href="/mzpm/login">Sign in</a><a href="/mzpm/dashboard">Publisher dashboard</a></div>
</div><div class="container footer-bottom"><span>© 2026 mzpm Cloud. All Rights Reserved.</span><span><span class="status-dot"></span>Part of <a href="/">Mozhi</a><span class="footer-divider">/</span><span lang="ta">மொழி</span></span></div></footer>`;

function nextCss() {
  const cssDir = join(SITE, "out", "_next", "static", "css");
  const files = readdirSync(cssDir)
    .filter((f) => f.endsWith(".css"))
    .sort();
  if (!files.length)
    throw new Error(
      "no built Next.js CSS under out/_next/static/css — run `next build` first",
    );
  return "/_next/static/css/" + files[0];
}

function build(route, title, desc, fragName, scripts = []) {
  const frag = readFileSync(join(FRAG, fragName), "utf8");
  const scriptTags = [
    "/mzpm/assets/mzpm.js",
    ...scripts.map((s) => `/mzpm/assets/${s}`),
  ]
    .map((s) => `<script src="${s}" defer></script>`)
    .join("\n");
  const page = `<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width, initial-scale=1"/>
<title>${htmlEscape(title)}</title>
<meta name="description" content="${htmlEscape(desc)}"/>
<meta name="application-name" content="mzpm Cloud"/>
<link rel="icon" href="/brand/mozhi-logo.png"/>
<link rel="stylesheet" href="${nextCss()}"/>
<link rel="stylesheet" href="/mzpm/assets/mzpm.css"/>
</head><body>
${HEADER}
<main id="main" class="mzpm-main">
${frag}
</main>
${FOOTER}
${scriptTags}
</body></html>
`;
  const dest = join(OUT, route);
  mkdirSync(dest, { recursive: true });
  writeFileSync(join(dest, "index.html"), page, "utf8");
  console.log(
    `built ${route}index.html  (${page.length.toLocaleString("en-US")} bytes)`,
  );
}

const PAGES = [
  [
    "",
    "mzpm Cloud — The package registry for Mozhi",
    "Publish, install and verify Mozhi packages with mzpm — one command, every package, integrity checked end to end. The official package registry for the Mozhi language.",
    "home.html",
    ["pages/home.js"],
  ],
  [
    "packages/",
    "Packages — mzpm Cloud",
    "Browse every package on mzpm Cloud, the official Mozhi package registry: downloads, versions and install commands for each package.",
    "packages.html",
    ["pages/packages.js"],
  ],
  [
    "search/",
    "Search — mzpm Cloud",
    "Search packages on mzpm Cloud by name, keyword or description and install them with one command.",
    "search.html",
    ["pages/search.js"],
  ],
  [
    "login/",
    "Sign in — mzpm Cloud",
    "Sign in to mzpm Cloud to publish packages, manage ownership and create API tokens.",
    "login.html",
    ["pages/login.js"],
  ],
  [
    "register/",
    "Create account — mzpm Cloud",
    "Create your mzpm Cloud publisher account: username, email verification and secure password.",
    "register.html",
    ["pages/register.js"],
  ],
  [
    "dashboard/",
    "Publisher dashboard — mzpm Cloud",
    "Manage your Mozhi packages, versions, API tokens, email verification and security activity on mzpm Cloud.",
    "dashboard.html",
    ["pages/dashboard.js"],
  ],
  [
    "profile/",
    "Publisher profile — mzpm Cloud",
    "Publisher profiles on mzpm Cloud: packages, downloads and join date for Mozhi developers.",
    "profile.html",
    ["pages/profile.js"],
  ],
  [
    "publish/",
    "Publish — mzpm Cloud",
    "How to publish a Mozhi package to mzpm Cloud: mz.toml manifest, tags, access levels, name checking and browser upload.",
    "publish.html",
    ["pages/publish.js"],
  ],
  [
    "docs/",
    "Documentation — mzpm Cloud",
    "mzpm Cloud documentation: install mzpm, register and sign in, install packages, the mz.toml manifest, lockfiles, publishing, tokens, security, configuration and troubleshooting.",
    "docs.html",
    [],
  ],
  [
    "api/",
    "Registry API — mzpm Cloud",
    "The mzpm Cloud REST API reference: endpoints for packages, search, downloads, accounts, tokens, publishing and ownership, with error codes and signing details.",
    "api.html",
    ["pages/api.js"],
  ],
  [
    "settings/",
    "Account settings — mzpm Cloud",
    "Update your mzpm Cloud account: email, password, notification preferences, email verification and account deletion.",
    "settings.html",
    ["pages/settings.js"],
  ],
];

for (const p of PAGES) build(...p);
console.log("mzpm pages built.");
