# Official APT implementation plan and release gates

## Inspection and constraints

- The website is a static Next.js export on Netlify with a Node distribution Function.
- Official nxmirror-db 1.1.1 is pinned; private uploads use <=1 MiB chunks. APT must reuse that SDK, connection and fail-closed CAS/storage probes, not introduce a second transport or Python backend.
- Existing release APIs are intentionally keyless under an earlier owner policy. The new request explicitly requires authenticated APT administration. New /api/apt/* mutations will require a separate server-only admin credential; old API contracts stay unchanged. Public /apt/* supports GET/HEAD only.
- Existing 3.12.0 is experimental. There is no approved stable release or configured official APT signing identity in this checkout. Do not relabel it stable or invent a fingerprint.
- The latest observed NxDB deployment failed true cross-request CAS (7–8 valid winners instead of one). APT publication/rollback must remain blocked until real atomicity is repaired and tested.
- Local dpkg-deb and gpgv exist; gpg, containers and a configured official signing service do not. Signing/verification can use pinned OpenPGP.js in Node. Real isolated native APT installation will run in CI with disposable package-manager state, never the workspace host's system package database.

## Implementation sequence

1. Strict Debian ar/tar/control/ELF validation and reproducible package builder using unchanged SHA256-pinned official archives. Install /usr/bin/mz and /usr/bin/mozhi; bundle complete notices; no maintainer scripts or downloads at install time. Declare runtime libc/libgcc dependencies.
2. Deterministic Packages/Packages.gz, SHA256 Release metadata with expiry and Acquire-By-Hash, real OpenPGP clear/detached signing and verification. Official encrypted key generation is an explicit operator command requiring a securely supplied passphrase. Never auto-create a production trust root.
3. Authenticated, chunked APT upload and immutable package registration in NxDB. Validate against an already-published stable Mozhi release's exact executable identity. Offline signer prepares the complete signed snapshot; backend independently validates signatures, package/index consistency and freshness before atomic pointer publication.
4. Immutable package/by-hash retention, snapshot history, authenticated CAS rollback to unexpired signed snapshots. No public writes, no server-side signing private key, no re-signing old data or forced freshness bypass. Per-process locks are not an atomicity solution.
5. Honest website section with copyable Ubuntu/Debian commands, signing/fingerprint information and actual live status/package links only when configured/published. Preserve install.sh and direct download URLs.
6. Automated parser/auth/signature/snapshot regression tests; real pinned-binary .deb builds for ARM64/AMD64; isolated APT update/install/reinstall/upgrade/remove and command checks on native CI. Explicit manual publication workflow gated by stable release, protected environment, signing secrets, administrator token and successful preview validation.
7. Deploy Preview before production. No production merge/deploy or APT publication in this task without the requested subsequent explicit approval and all gates passing.

## Missing infrastructure / operator actions

- A genuine approved stable release with native ARM64 and AMD64 archives, exact binary hashes and complete original licenses.
- Repaired/verified NxDB cross-request atomic write and delete visibility guarantees.
- An encrypted official signing key held in a dedicated signing environment, with backup/revocation/rotation procedure; securely configured passphrase and independently distributed public fingerprint.
- Functions-scoped APT admin token (>=256 bits), public key and pinned fingerprint. Scope preview credentials to an isolated preview database and signing identity.
- A protected GitHub environment for explicit APT publication; no signing credentials on untrusted PR jobs. Public key configuration must match the signer; TLS/domain and preview deployment must be verified.

No fake packages, unsigned metadata, placeholder keys or simulated successful installations will be published. Test-only keys and packages containing the real experimental runtime are isolated test artifacts, not official stable releases.
