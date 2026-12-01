# Mozhi official website

**Proprietary Software – All Rights Reserved.**

**© 2026 Mozhi. All Rights Reserved.**

Official website: https://cbmz.netlify.app/

Next.js / React / TypeScript static export. The single public installation page
is **https://cbmz.netlify.app/install**. It is HTML with verified binary-download
commands, not an executable script. Only compiled ELF installers and compiled-runtime payloads with their
original terms/notices/docs are served beneath that page. Installer implementation is outside `site/` and is
never copied into the public export.

## Development and deployment

```sh
cd site
npm ci
npm run build
npm run typecheck
npm run format:check
npm test
npm run preview
```

Node.js 22+ is needed to build this website, not to use the compiled installer or
native Mozhi. The preview binds `0.0.0.0:3000`, serves only `out/`, and accepts
proxied preview hosts. `npm run dev` starts Next development mode.

The root Netlify configuration remains site-only: base `site`, publish `out`,
command `npm run build`. Upload only `site/out/` for a manual deploy. No backend,
account IDs, tokens, runtime builds or language publication are part of a website
build. Fonts remain local. `SITE_URL`, `DEPLOY_PRIME_URL` and `URL` control general
metadata; the installation page declares the official canonical URL explicitly.
Existing security headers, immutable framework asset caching, search, mobile menu,
clipboard controls, documentation, examples, roadmap, legal page and 404 remain.
The language release exclusions still omit the website.

## Binary installation delivery

`lib/install-release.json` records real native-CI-built deployment assets and SHA256 pins
for both native Linux architectures. `scripts/prepare-installer.mjs` validates the approved compiled installers and runtime payloads with exact byte
sizes, SHA256 and ELF CPU before static export. All assets are rechecked;
corruption fails the build instead of being silently trusted.
No executable is run during the website build. The four reviewed compiled release assets under `public/install/` are intentional
deployment inputs (about 13 MB uncompressed in total), committed so Netlify can
atomically deploy the page, installers and runtime without private-registry
credentials. These required publication assets are the exception to the normal
no-build-output rule; intermediate toolchains/staging and `out/` remain ignored.
The build fails if artifacts are missing; no placeholder or source-build
fallback is allowed.

`lib/installation.ts` makes copyable commands from these exact pins. Commands
detect Linux/CPU with uname, download the selected binary, verify before chmod or
execution, then invoke install/update/status/uninstall. The native installer also
detects its platform, verifies the matching official runtime archive before
parsing it, validates its member hashes and ELF, and execution-tests it before
activation. Native source and release engineering live in `installer/` and
`scripts/website_release.py`, not the website. See `installer/WEBSITE.md`.

The approved release is **3.12.0 experimental native scalar/package-core**, not
the npm interpreter/launcher or full universal multi-language implementation.
The existing npm 3.10 and NXC 3.11 releases remain distinct and unchanged.
Original distributed release terms and third-party notices remain intact; this
website's proprietary notice does not retroactively replace them.

Always installs `~/.local/bin/mz`, with receipt-verified generations under
`~/.local/share/mozhi-native/`. No sudo, shell-profile changes or system-bin
fallback. Unrelated earlier mz commands are never silently migrated. The user
sets PATH explicitly. Updates reinstall this installer's approved version; a
future version requires reviewed pins and an explicit receipt migration policy.
Uninstall/status are local with a saved verified installer. Safe uninstall keeps
ownership/lock metadata and does not remove user programs or modified releases.
Normal failure recovery uses staging, atomic activation and a synced journal;
there is no exhaustive power-loss or hostile-same-user guarantee.

The website publishes no implementation browsing links, installer source,
source archives or unverified executable fallbacks. No installer source or release source archive is in the public directory.

## Validation

```sh
npx playwright install --with-deps chromium
npm run test:browser
```

Static tests check all pages/links/assets, ownership notices, third-party metadata,
release isolation, canonical installation entry, both compiled ELF downloads,
SHA256 pins, and absence of legacy script delivery or exposed installer source.
Browser tests check seven pages at four viewport widths, keyboard search/mobile
navigation, examples, clipboard, binary downloads, bootstrap tamper rejection,
FAQ/404 and automated WCAG AA scans (not full accessibility certification).

Native runtime/installer security and real program lifecycle tests run separately
on native Ubuntu 24.04 x86_64 and ARM64 runners before release publication. They
are not inferred from a cross-build. See the release notes for the exact source,
workflow run and GNU libc baseline. Native Android/Termux is unsupported and
Android proot is not device-tested. Production hosting status is separate from
successful source merge, build or release publication.
