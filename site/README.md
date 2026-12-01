# Mozhi official website

An independent **Next.js 16 / React 19 / TypeScript** website in `site/`.
It exports static HTML/CSS/JS to `site/out/`; it does not build, run, download or
publish Mozhi binaries. Official logo/banner originals are copied into
`public/brand/` so deployment needs no assets outside this folder.

## Local development

Node.js 22+ and npm are required only for website development/building:

```sh
cd site
npm ci
npm run dev
```

The development server listens on `0.0.0.0:3000`. To test the actual static
production export instead:

```sh
npm run build
npm run preview
```

`npm start` is also the static preview server, **not** `next start` (which is
incompatible with static export). All browser-facing links/assets are relative
to the website origin. Fonts are bundled npm assets, not Google Fonts requests.
There is no backend, analytics, secret, runtime API or database requirement.

## Pages and interactions

- `/`: official homepage, profile-specific install commands, source examples,
  feature overview, roadmap preview and FAQ.
- `/docs/`: native quick start, profile comparison, language basics, stdin,
  MZX packages and host standalone builds.
- `/playground/`: **read-only example explorer**, not browser execution. Output
  is a documented reference, never a fake remote/compiler result.
- `/roadmap/`: clearly distinguishes implemented phase 1 from future foreign
  adapters, WASM/platform work, supply-chain/security work.
- `/releases/`: separates 3.12 source development, earlier 3.11 native
  publication and the older npm 3.10 full-language CLI.
- Custom 404 page; keyboard-searchable docs (`Ctrl/Cmd+K`), mobile navigation,
  accessible disclosures, copy commands and selectable source examples.

Content deliberately avoids claiming the full Universal Build System is ready.
Updating the site does not update or publish any installed runtime.

## Deploy only the website to Netlify

Root `netlify.toml` is the single deployment configuration:

| Setting | Value |
| --- | --- |
| Repository | `crossberry-in/mozhi` |
| Base directory | `site` |
| Build command | `npm run build` |
| Publish directory | `out` (relative to base, i.e. `site/out`) |
| Node version | `22` |
| Framework runtime | Static export; no server functions/Next adapter needed |

In Netlify, import the Git repository and select the branch containing this
code (use `main` after it is merged there). Allow the committed Netlify config
to supply build settings; remove conflicting UI overrides. Netlify's dependency
installation runs in `site/` and uses `package-lock.json`.

The build's `URL`/`DEPLOY_PRIME_URL` supplies the Open Graph image origin. An
optional `SITE_URL=https://your-domain.example` overrides it for a custom domain.
Local builds use localhost metadata until a production origin is supplied;
no unowned live domain is assumed. Custom domains/HTTPS are managed in Netlify.

The ignore hook `scripts/netlify-ignore.mjs`:

- Builds the initial deploy or when history is unavailable.
- Builds changes to `site/` or `netlify.toml`.
- Skips runtime/compiler-only commits.
- Builds on Git errors rather than silently skipping an update.

For a manual static deploy, run `npm ci` and `npm run build` inside `site/`,
with `SITE_URL` set to your actual production origin if known. Upload the
**contents of `site/out/` only** through Netlify's manual deploy UI. Do not
upload the repository, `site/` source tree or `.next/` output.

No account, site ID, token or custom domain is embedded in this repository.
Never place Netlify tokens in source, public environment variables or chat.

**Deployment status for this task:** the production export and live sandbox
preview were tested. A Netlify production deploy was **not performed**: the
Netlify connector is unsupported here and sandbox outbound access does not
include Netlify. The preview is not a Netlify production URL. No Git commit,
push, PR or release was performed for this website task.

## Kept out of Mozhi releases

- Website package is `private: true`; npm runtime packages already use explicit
  file allowlists that omit `site/`.
- `.gitattributes` marks `/site` and `/netlify.toml` `export-ignore` for Git source
  archives. The explicit source-tar script also excludes `./site` and the config.
- Compiler/runtime/package workflows already use scoped inputs or explicit
  artifact staging. The previously broad interpreter push/PR workflow now ignores
  changes limited to `site/**` and `netlify.toml`.
- Website-only CI has its own path filters. Website updates do not trigger Mozhi
  publication; explicit release/tag operations remain separate actions.
- `node_modules/`, `.next/`, `out/`, local env files, Playwright reports/results
  and `.netlify/` are ignored. **Do not Git-ignore `site/` itself**: its sources
  must be tracked for Git-based Netlify deployment.

## Validation

```sh
npm run typecheck
npm run build
npm test
# Contributor browser checks (Chromium download only needed for testing):
npx playwright install --with-deps chromium
npm run test:browser
```

Executed locally:

- Production Next static export and strict TypeScript: passed.
- Six Node tests: page/link/asset checks, brand identity, release isolation,
  Netlify ignore-hook behavior and an actual exclusion-tested tar archive.
- Fourteen Chromium/Playwright tests: five-page responsive checks at 360, 390,
  768 and 1440 px; search/keyboard/no-results/navigation, mobile menu, install-tab
  clipboard, all example outputs, FAQ and HTTP 404 behavior.
- Automated axe WCAG 2/2.1 AA scans across all five pages: zero violations.
  This is automated coverage, not a full accessibility certification.
- npm audit: zero known vulnerabilities at installation time.

A temporary npm-supplied headless Chromium plus bundled NSS libraries was used
for local browser checks, stored only in ignored interpreter build output. Those
are not dependencies of the site or deployed artifacts. The committed browser
suite normally uses Playwright's installed Chromium; an optional
`PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH` supports an existing developer browser.
The CI workflow is prepared, not dispatched.
