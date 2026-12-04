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
clipboard controls, documentation, examples, futures, roadmap, legal page and 404
remain. The language release exclusions still omit the website.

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
execution, then invoke install/update/migrate/status/uninstall. The native installer also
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
fallback. Verified legacy website v1 installations are safely migrated; unrelated commands are never adopted. The user
sets PATH explicitly. Updates use this installer's approved version and are idempotent when already current; a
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
Browser tests check eight pages at four viewport widths, keyboard search/mobile
navigation, examples, clipboard, binary downloads, bootstrap tamper rejection,
FAQ/404 and automated WCAG AA scans (not full accessibility certification).

Native runtime/installer security and real program lifecycle tests run separately
on native Ubuntu 24.04 x86_64 and ARM64 runners before release publication. They
are not inferred from a cross-build. See the release notes for the exact source,
workflow run and GNU libc baseline. Native Android/Termux is unsupported and
Android proot is not device-tested. Production hosting status is separate from
successful source merge, build or release publication.

## Legacy compatibility (installer 0.3.0)

Legacy website v1 markers, canonical 3.10.0 receipts, CPU and original pinned
executable/license hashes are checked before migration. Both absolute and relative
managed bin symlinks are accepted; arbitrary links are not. `install`, `update` and
`migrate` stage a verified native release, then atomically replace only the exact
legacy link under both installers' lock protocols. A recovery journal restores
the previous link on failure. The old runtime, receipt, terms, directories and
PATH blocks are not deleted, even after success. This is an explicit profile
change from the 3.10 interpreter to the narrower 3.12 native runtime, not language
feature parity. Status explains the layout/version/CPU/path/owner/integrity/update
state without executing legacy binaries.

A compiled dispatcher in the new managed generation implements `mz update`.
Ordinary arguments are forwarded via direct exec to the byte-identical native
runtime stored as `bin/mz-runtime`; there is no shell or replacement engine.
Receipts verify both dispatcher and runtime before execution. Original 0.2 native
installations keep working and can be upgraded using the downloaded 0.3 installer.
The default 3.11 NXC build remains unchanged in behavior. No compiler, language,
3.12 payload archive or ABI modification is part of this compatibility update.

## Installer transaction correction (0.3.1)

Installer downloads plus matching `install/SHA256SUMS` are pinned and compared
byte-for-byte with reproducible Go 1.24.3 native-gate builds. Runtime archives
remain unchanged. Raw-runtime architecture/SHA/version/program checks take
place in temporary storage before native ownership metadata or releases exist.
A second check covers the installed candidate before either active link changes.
Expected/actual version, stdout, stderr and execution failures are bounded and
quoted on mismatch; verification is never bypassed. SIGINT/SIGTERM unwind normal
cleanup; incomplete/interrupted stores are explicitly identified by status.
Status now separates release version, CPU, binary path, integrity and runtime
verification. A failed preflight does not modify legacy 3.10 files or links.

## Node.js / official NxDB release platform

`server/README.md` documents the official `nxmirror-db@1.1.1` integration,
server-only environment, bounded resumable upload protocol, atomic manual
publication, immutable versioned downloads, agent client and readiness limits.
`netlify/functions/distribution.mjs` is the Node.js serverless entry; frontend
static export remains intact. `/install.sh` is now the sole public shell
installer, replacing the previous no-shell policy at the user's request.
Existing pinned compiled recovery downloads remain available until live NxDB
upload/publish verification is complete. No old runtime archives are rewritten
and no releases are fabricated or auto-published. Existing legacy/native bin
links are refused by the new shell installer rather than overwritten.

## Shell installer resilience and platform reach (0.3.2 shell flow)

The shell installer downloads with retries and a pinned CDN fallback:
metadata comes from `/api/releases/latest` first and
`/install/metadata.json` (generated from the pinned archives at build time
by `scripts/prepare-installer.mjs`, which parses the archives in pure Node
without executing tar) second; the runtime binary comes from the
distribution API first and the SHA256-pinned CDN runtime archive second,
extracted and verified against the same metadata hash before anything
executes. Terminal output is colored and animated (spinner plus byte
progress) with `NO_COLOR` and non-TTY fallbacks. Platform detection routes
macOS and Windows users to the supported npm 3.10 CLI path (`--npm`
automates it on macOS) instead of pretending native support exists; musl
systems such as Alpine proceed with an explicit warning and the existing
execution smoke test as the gate. `--deb` builds a system package from the
verified runtime archive for Debian/Ubuntu (root installs, otherwise the
exact `sudo dpkg -i` command is printed), and `--help` documents the flags.
All original security guarantees are unchanged: strict bounded JSON
decoding, SHA256/ELF/size verification, execution smoke tests before
activation, receipt/transaction/atomic-link installation, and legacy link
preservation.

Run `npm run test:distribution` for real-SDK/local-SQLite HTTP contract tests
(not a live NxDB claim). Native jobs also exercise the actual shell installer
against the SHA256-pinned unchanged runtime archives on each real architecture.
Live database authentication/storage/upload/publish/rollback must be reported
separately from contract tests; never mark these successful just because
`NxDB.connect()` returned an object.
