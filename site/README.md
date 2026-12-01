# Mozhi official website

**Proprietary Software – All Rights Reserved.**

**© 2026 Mozhi. All Rights Reserved.**

Official website: https://cbmz.netlify.app/

This independent Next.js 16 / React 19 / TypeScript website exports static
HTML/CSS/JS to `site/out/`. It does not build or publish Mozhi binaries; the
website ships a shell installer for an existing official compiled release.
The proprietary notice for this website is in `LICENSE.txt`; it does not change
any language implementation files or the terms accompanying earlier releases.

## Website content policy

- Present Mozhi as a proprietary closed-source programming language.
- Do not publish implementation browsing, unrestricted implementation download or contribution links.
  Approved compiled releases and their original distribution terms remain available.
- Preserve language documentation, user-authored `.mz` examples, API/CLI guidance,
  installation information, compiler/interpreter explanations and MZX details.
- Keep implemented, experimental and planned features clearly distinguished.
- Do not invent a 3.12 installer or public package. The documented npm 3.10
  installation remains version-scoped and subject to its accompanying terms.
- Keep third-party package metadata, attributions and required notices intact.
  They describe those components, not Mozhi's ownership status. The website
  package itself is private and marked `UNLICENSED` (no public permission grant).

The logo is unchanged. The website's social banner retains its original layout
and imagery, with the earlier “OPEN” label replaced by “PROPRIETARY”. No original
brand file outside `site/` is changed.

## Local development

Requires Node.js 22+ and npm:

```sh
cd site
npm ci
npm run dev
```

The server listens on `0.0.0.0:3000`. To preview the actual static export:

```sh
npm run build
npm run preview
```

`npm start` also serves the static export, not a Next server. Fonts are bundled
locally, including Tamil support. There is no backend, analytics, credential,
runtime API or database requirement.

## Pages and interactions

- `/`: homepage, CLI profile selector, examples, feature overview and FAQ.
- `/docs/`: installation, language basics, compiler/interpreter information,
  stdin, MZX compatibility and standalone builds.
- `/playground/`: read-only example explorer with honest reference output.
- `/roadmap/`: implemented package core versus proposed foreign adapters,
  additional platforms, and security/supply-chain work.
- `/releases/`: profile-specific availability, announcements and validation.
- `/install/`: checksummed Linux interpreter installation, platform instructions,
  verified update/status/uninstall commands and Android Linux caveats.
- `/install.sh` and `/install.sha256`: static installer and matching integrity record.
- `/legal/`: proprietary ownership notice and software distribution terms.
- Custom 404, keyboard docs search, mobile navigation, copy buttons and FAQ
  disclosures retain their existing behavior.

## Netlify deployment

Existing root `netlify.toml` remains unchanged:

| Setting           | Value                                                |
| ----------------- | ---------------------------------------------------- |
| Base directory    | `site`                                               |
| Build command     | `npm run build`                                      |
| Publish directory | `out` (relative to base)                             |
| Node version      | `22`                                                 |
| Output            | Static website only; no functions or runtime adapter |

The existing Netlify integration should build the branch containing the approved
website changes. A manual deploy must upload only the contents of `site/out/`,
never the entire project or `.next/`.

`SITE_URL`, `DEPLOY_PRIME_URL` or `URL` can set the metadata origin. The default
is the supplied official URL, `https://cbmz.netlify.app`. No account ID or token
is embedded in the website. Keep credentials out of all public build variables.

The existing ignore hook builds initial deploys and website/config changes,
skips runtime-only changes, and builds if Git history cannot be checked safely.
Website updates remain isolated from language releases and package publication.
Generated output, dependency directories, reports and local environment files
remain ignored.

This content update does not itself publish a deployment. Commit, push, merge
and hosting deployment remain separate operations.

## Validation

```sh
npm run format:check
npm run typecheck
npm run build
npm test
npx playwright install --with-deps chromium
npm run test:browser
```

The checks cover static pages, internal links/assets, profile-specific commands,
proprietary notices, absence of public implementation links, dependency notice
preservation, release isolation, responsive layouts, keyboard search, mobile
navigation, clipboard, example output, FAQ/404 behavior and automated WCAG AA
scans. Automated accessibility checks are not full certification.

## Installer maintenance and security

The official endpoint is `https://cbmz.netlify.app/install.sh`. `/install/` embeds
copyable download → SHA256 check → execute commands. Never document an unchecked
pipe-to-shell command. `lib/installation.ts` computes the bootstrap hash from the
exact public script at build time. The build prepares `public/install.sha256`
and rejects disagreement between `public/install.sh` and
`lib/install-release.json`. Netlify headers prevent transformation/caching of the
bootstrap/checksum. Deploy the complete export together; if stale content causes
a mismatch, refresh the official page, never bypass verification.

The fixed artifact is the real official npm `@crossberryweb/mozhi` 3.10.0 tarball.
Its archive SHA256 was independently calculated after checking the published npm
SHA512 integrity; executable hashes agree with the package's bundled checksums.
Only the selected fixed executable and original release terms are read, after
archive verification. The downloaded executable's SHA256, size and ELF64 CPU are
verified before it is given execution permission or run. No package scripts,
Node/npm dependency, custom URL overrides, sudo or arbitrary latest resolution.

This is the interpreter, **not** the npm launcher or the native 3.12 development
runtime. No unpublished 3.12 URL is invented. Current `update` safely reinstalls
the approved 3.10.0 version. When approving a different version, review the real
published artifact, archive and executable pins, ELF targets, original terms,
and the old-generation receipt migration policy together; the current installer
fails closed on unknown versions. Never silently broaden that policy.

Managed files live under `~/.local/share/mozhi-website/`, with a symlink at
`~/.local/bin/mz`. Staging plus atomic symlink activation keeps an existing
installation available on ordinary download/verification errors. Post-activation
failure attempts rollback. A per-store lock prevents concurrent installers.
Power-loss/crash recovery and resistance to a malicious same-user process are
not guaranteed. Unrelated executables, redirected paths, unsafe permissions,
unknown receipts and edited managed releases fail closed. Old verified
generations remain until uninstall. Only exact marked PATH blocks are removed;
user source files and unrelated settings remain. Ownership directories are kept.
Bash login overrides and Zsh profiles are supported. Fish/custom shell users
configure PATH themselves with `install --no-modify-path`.

Normal `npm test` runs offline failure-path tests and skips native fixture cases
unless explicitly supplied the **real pinned artifact**. To run all installer
integration tests, download the official tarball into a temporary directory (do
not add binaries to Git), verify it against `lib/install-release.json`, then run:

```sh
MOZHI_INSTALLER_TEST_ARCHIVE=/absolute/path/mozhi-3.10.0.tgz npm test
```

The test harness rechecks the fixture hash; mock download transport does not
replace integrity checks or simulate a successful interpreter. Tests cover
install/version/program execution/update/status/offline uninstall, PATH profiles,
spaces in HOME, existing commands, locks, markers, unsafe symlinks/hardlinks,
truncation, same-size corruption, extraction tampering, changed managed files,
failed-update preservation, activation rollback and ARM64 target selection.

Validation for this update: production export and strict TypeScript pass;
**20 static/installer tests pass with the approved artifact (no skips)**.
A separate real HTTPS download/install/update/uninstall succeeded on Linux
x86_64. ARM64 binary integrity/ELF metadata and fail-closed target selection are
checked, not ARM64 hardware execution. Android proot instructions are untested.
**18 Chromium browser tests pass**, including seven automated WCAG AA scans,
all seven pages at 360/390/768/1440 px, and exact installer command clipboard /
endpoint checks. Automated scans are not full accessibility certification.
All changes remain in `site/`; runtime files and root/third-party licenses are
unchanged.
