# Official Mozhi APT distribution

## Status and trust boundary

Implementation is provided, but **no official stable APT repository is activated
or certified yet**. See APT-PLAN.md for inspected architecture and prerequisites.
The only pinned runtime here is genuine **experimental** 3.12.0; it is not
promoted to stable. No official private key, public fingerprint or admin token
has been fabricated. NxDB's previously observed cross-request CAS failure still
blocks publication. Existing install.sh, direct URLs and keyless release API
contracts are unchanged by the APT addition.

The new /api/apt administration namespace is authenticated. This is an explicit
exception to the prior owner-requested keyless legacy release API. The latter is
not a trust root for unattended signing: an operator must independently approve
the exact stable source metadata digest, and the protected signer signs the
validated package/index bytes. Public /apt paths support GET/HEAD only.

## Layout and consistency

- `/apt/key.gpg`: ASCII-armored **public** key, intentionally compatible with the
  documented `gpg --dearmor` bootstrap command despite its .gpg URL suffix.
- `/apt/dists/stable/{InRelease,Release,Release.gpg}`
- `/apt/dists/stable/main/binary-{arm64,amd64}/{Packages,Packages.gz}`
- `/apt/dists/stable/main/binary-<arch>/by-hash/SHA256/<digest>`
- `/apt/pool/main/mozhi_<version>_<arch>.deb`
- `/api/apt/status`: actual active snapshot, stable version, available
  architectures, pinned fingerprint, expiry and public package identities. It
  returns unavailable when not configured, unpublished or expired.

Only explicitly included complete architectures appear in signed metadata. The
manual standard workflow builds both; a failed architecture stops that workflow
before signing/publication. An explicitly reviewed single-architecture snapshot
is supported by the API. Absent/unsupported architecture URLs return 404.

Indexes and SHA256 Release fields are deterministic. Release has Date,
Valid-Until (seven days by default; maximum fourteen), stable suite/main component,
exact architecture set and Acquire-By-Hash. Both cleartext and detached real
OpenPGP signatures must validate against the pinned public fingerprint using
SHA256. Future/expired metadata, extra files, mismatched indexes, unsigned data
and invalid signatures fail publication. Expired public metadata stays expired;
no expiry or apt signature verification bypass exists.

Package rows and signed snapshots are immutable. The active pointer and retained
publication history change together in one conditional `UPDATE ... RETURNING`,
after a fresh real CAS/private-storage readiness proof. By-hash indexes and pool
files referenced by previously published snapshots remain available, avoiding
APT update/download races. Nothing is garbage-collected by broad prefix.
History is conservatively capped at 64 distinct snapshots; publication then
fails closed rather than deleting old references. Plan a reviewed retention/
capacity migration before reaching that limit.

## Packages and validation

The builder uses `dpkg-deb`, not custom fake .deb output. Source archives and
inner executable hashes are verified. Packages contain original native bytes at
both `/usr/bin/mz` and `/usr/bin/mozhi` (identical regular executables), original
complete license/copyright notices, and version/architecture/hash/channel data
under `/usr/share/doc/mozhi/`. Permissions are 0755 executables / 0644 documents.
No maintainer scripts, network hooks, downloaded dependencies or build tools are
required on the end-user machine. Runtime dependencies: libc6 >= 2.34 and
libgcc-s1. ELF program headers, dynamic loader and DT_NEEDED SONAMEs are checked
against this declared system-library profile; RPATH/RUNPATH and undeclared
libraries fail packaging/publication instead of assuming build-runner libraries
exist on the user's machine. Future dependency additions need a reviewed
Depends/validator change. Package name mozhi, Maintainer Mozhi Official, Section devel, Priority
optional, and exact upstream numeric version are enforced.

The backend independently parses bounded Debian ar and gzip tar archives. Only
the supported three-member .deb structure is accepted; only the expected control
file and four regular payload files are allowed. Links, devices, maintainer
scripts, traversal, duplicate members, unsafe modes, non-root ownership, oversized
expansion, unexpected files and wrong control/ELF/version/hash/notice identities
are rejected. Packages must match an already-published stable native/run-profile
release, not an uploaded arbitrary executable. All package bytes are revalidated
again before snapshot publication.

The server never executes uploads or holds the private signing key. Official
Node nxmirror-db 1.1.1 is reused through existing deadline/retry/probe wrappers;
OpenPGP.js 6.3.3 (pinned npm dependency) provides actual signing/verification.
No Python backend or guessed SDK methods are introduced.

## Operator configuration (no values in Git/chat)

Netlify **Functions scope**, independently for preview and production:

- Existing NxDB database identity/authentication settings.
- `MOZHI_APT_ADMIN_TOKEN`: cryptographically random base64url, 43–128 characters
  (generate from at least 32 random bytes using your secret manager).
- `MOZHI_APT_PUBLIC_KEY_B64`: base64 of the ASCII public key only.
- `MOZHI_APT_FINGERPRINT`: independently reviewed full public fingerprint.

Dedicated signing environment / protected GitHub environment only:

- Secret `MOZHI_APT_PRIVATE_KEY_B64`: base64 encrypted private key.
- Secret `MOZHI_APT_KEY_PASSPHRASE`: strong secret passphrase.
- Secret `MOZHI_APT_ADMIN_TOKEN`: matching target APT administrator token.
- Variables `MOZHI_APT_PUBLIC_KEY_B64`, `MOZHI_APT_FINGERPRINT`.

Configure required reviewers, trusted branch restrictions and minimal access for
`mozhi-apt-preview` and `mozhi-apt-production`. GitHub may create a referenced
environment without protection: an operator must configure reviewers **before**
storing secrets or dispatching publication. No signing/admin secrets are passed
to PR test jobs or bundled into frontend JavaScript. Prefer a dedicated isolated
preview NxDB database and non-production key. Neither passphrase nor private key
belongs in Netlify, URLs, command-line arguments, workflow logs or public files.

### Key creation, custody and rotation

In the dedicated signing environment, securely provision the passphrase as
MOZHI_APT_KEY_PASSPHRASE, then explicitly run:

```sh
node site/agent/apt.mjs keygen --directory .apt-private
```

The directory must not already exist. It is created mode 0700; encrypted private
key and revocation certificate are 0600. Only public key and fingerprint may be
exported for distribution. The .apt-private path and *.private.asc files are
Git-ignored, but ignores are not a secret manager: immediately transfer private
material/revocation certificate to approved encrypted offline backup/signing
storage. Never upload that directory as an artifact or to Netlify. This command
has **not** been run for an official key in this implementation.

Keys are RSA3072, encrypted, with two-year expiry. Document key ownership,
backup recovery and emergency revocation before activation. Distribute the
fingerprint independently from the same HTTPS endpoint. On compromise, stop
publication, revoke/re-provision the signer, explicitly update clients' pinned
trust and re-sign verified metadata through the reviewed release procedure.
Single-key pinning is intentional; automatic multi-key rollover is not
implemented. A reviewed overlap/migration plan is required for rotation; do not
silently change a client's trust root or promise old-key rollback after rotation.

Fresh signed metadata is needed before Valid-Until even without a new version.
Re-sign the same verified packages and publish a new authenticated snapshot;
never extend validity on the server without a new signature. Missed refreshes
fail safe. Monitor expiry and 64-snapshot capacity; scheduled unattended signing
is not enabled by default.

## Manual build, sign and publish

First repair/verify NxDB atomicity and deploy the candidate to a Netlify preview.
Obtain and independently review the **exact** published stable metadata response
from `/api/releases/<version>`; preserve its bytes and compute its SHA256. The
legacy source API is keyless, so do not sign an arbitrary caller-selected release
automatically. Confirm both genuine archives, original binary identities,
licenses and native tests before approval.

```sh
# No API signing credentials are needed for preparation.
node site/agent/apt.mjs prepare \
  --origin https://deploy-preview-15--cbmz.netlify.app \
  --release reviewed-stable-release.json --directory apt-staging

# Private signing environment; secrets supplied via its secure environment.
node site/agent/apt.mjs sign --directory apt-staging

# Admin-authenticated, fail-closed, no ambiguous mutation retries.
node site/agent/apt.mjs publish \
  --origin https://deploy-preview-15--cbmz.netlify.app --directory apt-staging

# Read-only verification; supply the actual independently approved fingerprint.
node site/agent/apt-live-verify.mjs ORIGIN APPROVED_PUBLIC_FINGERPRINT
```

There is no auto-publish hook on the intentionally public/keyless legacy publish
endpoint. `.github/workflows/apt.yml` implements the reviewed stable-release APT
continuation: native tests -> exact approved source digest -> package builds ->
signing in a protected environment -> authenticated uploads -> independently
verified signed atomic snapshot -> real Ubuntu/Debian native APT verification.
It runs publication only on an explicitly approved workflow_dispatch. Production
also requires a successful preview workflow's two live native jobs on the exact
same commit plus the production protected-environment approval. Do not approve
production until preview endpoint/signature/install results have been reviewed.

The API can accept large packages through <=1 MiB parts, full package <=16 MiB,
expanded payload <=64 MiB, signed metadata file <=512 KiB, publication JSON <=2 MiB.
Never send a large .deb as one Netlify buffered request. Admin mutations are
bounded by the existing SDK operation deadlines and a 45-second operation scope.
Public package bytes stream through integrity-checked private chunks with a
45-second deadline. Backend provider failures preserve failure status and do not
expose credentials/provider error bodies.

## New API

Every mutation requires `Authorization: Bearer <APT administrator credential>`:

1. `POST /api/apt/uploads` with version, architecture, size, sha256 -> upload ID,
   part_size/count. Source must already be a published stable release.
2. `PUT /api/apt/uploads/:id/parts/:index` with raw bytes and X-Content-SHA256.
3. `POST /api/apt/uploads/:id/complete` -> validated immutable package descriptor.
4. `POST /api/apt/publish` with expected_revision, explicit architectures,
   package descriptors and base64-encoded signed metadata files. The server
   recomputes indexes, verifies signatures and checks all referenced packages
   before updating the pointer. A stale revision returns 409, not silent overwrite.
5. `POST /api/apt/rollback` with expected_revision and previously published
   snapshot ID. Signatures/key/freshness are rechecked; expired, unknown or invalid
   snapshots cannot be selected. No public signing endpoint exists.

Uploads and snapshot intents remain private until referenced by publication.
Interrupted/losing uploads can leave private orphan objects/intents. Automatic
orphan GC is deliberately not implemented: retain intent records and diagnose
unknown outcomes; an operator must prove non-reference against retained history
before scoped cleanup. Never run broad-prefix deletion. This limitation does not
expose drafts or permit an incomplete active repository.

## End-user commands (only after activation)

Prerequisites: supported Ubuntu/Debian release, ca-certificates, curl, gnupg.
Verify the published fingerprint independently before importing the key.

```sh
curl -fsSL https://cbmz.netlify.app/apt/key.gpg \
  | sudo gpg --dearmor -o /usr/share/keyrings/mozhi.gpg

echo "deb [arch=arm64,amd64 signed-by=/usr/share/keyrings/mozhi.gpg] https://cbmz.netlify.app/apt stable main" \
  | sudo tee /etc/apt/sources.list.d/mozhi.list

sudo apt update
sudo apt install mozhi
mozhi --version
mz --version

sudo apt update
sudo apt upgrade mozhi
sudo apt remove mozhi
```

APT manages only package-owned /usr paths; it does not delete home-based store,
projects or receipts. Home-/usr/local-managed commands may shadow /usr/bin;
inspect command -v before switching. Back up unmanaged /usr/bin/mz or mozhi files
before installation. Do not use dpkg force-overwrite on another package. Removal
does not uninstall or migrate old home-managed installers.

## Validation record and remaining prerequisites

- Actual original ARM64/AMD64 .deb contents are validated with dpkg-deb and the
  backend parser; complete notices and both executable names are checked.
- Real temporary test-key InRelease and detached signatures pass system gpgv.
- Actual pinned SDK HTTP/SQLite integration tests cover auth before connection,
  source stable gating, private drafts, signed publication, bad signatures,
  architecture completeness, immutable pool, retained by-hash objects, rollback,
  stale revisions and unsafe-provider fail-closed behavior.
- Local Debian 12 **AMD64** test ran real apt update/install, both --version
  commands, runtime smoke, no-op upgrade and removal in disposable state/root.
  Altered package hashes, unsigned metadata and missing packages were rejected.
  The host dpkg status hash was unchanged. No sudo/system dpkg writes were used.
- GitHub Actions run [46831789971](https://github.com/crossberry-in/mozhi/actions/runs/46831789971)
  at commit `2cb68ac` passed native ARM64 **and** AMD64 tests on Ubuntu 24.04 and
  Debian Bookworm containers, including real APT install/commands/smoke/no-op
  upgrade/remove and tamper rejection. Tests use ephemeral non-official keys and
  unchanged experimental 3.12.0 binaries. Unit source-catalog stable markers are
  isolated synthetic metadata, not a published stable release. No fake
  executable or public test package is produced.
- That run also verified the actual Netlify PR preview APT routes/authentication
  guards fail closed without configuration and `/install.sh` matches the
  existing installer byte-for-byte. This is **surface/guard validation only**,
  not an activated official repository or live remote-package install proof.
- Local regression at `7410e27`: distribution **51/51**, static **12/12**,
  typecheck and formatting passed. Independent authenticated concurrent
  publications have exactly one winner in the SQLite/real-SDK contract fixture;
  this does **not** establish the remote provider's atomicity.
- **Version-changing apt upgrade is not yet certified**: only one genuine source
  runtime is available here. The upgrade command runs against that version as a
  real no-op. Two genuine approved releases are needed for end-to-end version
  transition certification. Do not relabel binaries to manufacture such a test.
- Live official preview key/metadata/package signatures and native remote APT
  installs are not certified until a genuine stable release, signing identity,
  authenticated environment and repaired NxDB atomicity exist. The live workflow
  and verification tools are ready but have not been run with official secrets.
- No production deployment/publication is performed in this task. It requires
  the requested explicit subsequent approval and successful live preview proof.


## Signing dependency notice

The server/offline signer uses unmodified, exact-pinned **OpenPGP.js 6.3.3**
(`openpgp`), licensed **LGPL-3.0-or-later** (package spelling `LGPL-3.0+`).
Upstream source: https://github.com/openpgpjs/openpgpjs/tree/v6.3.3 .
The installed package carries its upstream `LICENSE`; preserve that notice and
applicable LGPL/GPL terms with any redistribution of the dependency. It is
loaded as an external server module, not included in the Debian runtime payload
or the website's client code. This does not relicense Mozhi or its bundled native
runtime notices. Dependency modifications or alternative bundling need separate
license review; no such modifications are made here.
