# NxDB tar.gz delivery and shell installation

## Intended path

```
unchanged architecture-specific tar.gz
  -> official Node client preflight
  -> keyless Mozhi API (private official NxDB storage chunks)
  -> explicit publish / verified legacy archive attachment
  -> GET /<version>/<architecture>.tar.gz
  -> install.sh: verify compressed bytes -> extract canonical mz only
  -> verify executable hash, CPU, version, smoke -> atomic activation
```

This path does **not** download runtime archives from the website static
`/install/` directory. Those existing, pinned source artifacts are inputs to
publication and native test fixtures, not an installer fallback. No archive,
executable, version, or existing checksum file has been regenerated or relabeled.
There is no downloaded helper script, jq, Python or Node runtime on the user's
machine. Linux prerequisites now include `tar` and `gzip` as well as the existing
curl/coreutils/flock tools.

## API and compatibility

The official client `site/agent/releases.mjs upload` only accepts `.tar.gz` and
preflights its complete contents and original notices before making any request.
`begin_archive` uses the existing chunk upload contract and `complete` endpoint.
Archive sessions are distinguished by an additive table
`mozhi_distribution_archive_uploads(id)`, leaving legacy session columns intact.
The old `begin` operation and old immutable `.bin` downloads remain compatibility
paths for legacy clients; the official upload client, release UI and shell
installer no longer use them. Removing historical URLs would break receipts and
already-published consumers, so no historical release is deleted.

Fresh archives are kept under `release.archives[architecture]`, alongside any
legacy `release.files` entries. The public metadata `files[architecture]` prefers
a verified archive when one exists, otherwise it still describes the legacy
file. For an archive it contains:

```json
{
  "filename": "linux-x86_64.tar.gz",
  "url": "/3.12.0/linux-x86_64.tar.gz",
  "format": "tar.gz",
  "sha256": "<archive SHA256>",
  "size": 387810,
  "executable": {
    "path": "mozhi/linux-x86_64/bin/mz",
    "sha256": "<executable SHA256>",
    "size": 890464
  }
}
```

`filenames` also advertises tar.gz instead of bin. This is an intentional delivery
metadata change: consumers must read the URL/format and not assume `.bin` or use
an archive hash as a binary hash. The binary's old hash is unchanged and now also
available under `executable.sha256`. New archive-only releases have no `.bin`
download route. Archives use application/gzip, a filename attachment, the archive
checksum/ETag, immutable versioned caching and no-store latest aliases. HEAD is
supported; ranges remain rejected.

### Existing 3.12.0 migration

An existing published raw-binary release may receive one archive per architecture
**only** if the archive executable size and SHA256 exactly match the old binary
and its complete legal notices match the release. Its release notes/channel/
smoke profile must also match at begin. This is not a binary replacement or a
republish: old `.bin` bytes, publication timestamp and latest selection remain
unchanged. Different binaries/notices and duplicate/replacement archives fail
closed. Archive attachment still requires the same critical CAS/storage readiness
as every other write. Each architecture attaches atomically; a partial attachment
can be resumed by the explicit agent, but an architecture without an archive is
not installable by the new archive-only shell.

The explicit `release-312.mjs ORIGIN --publish` operation validates both unchanged
local archives against installer/website-release.json, runs the mandatory live
readiness gate, reviews existing metadata, uploads only missing archives, and
publishes only if the release was a draft. It does not republish an existing
published release or move its latest pointer. It has **not been executed** for
this change. No workflow publishes automatically on a pull request.

## Validation before distribution

The server never executes an upload. `release-archive.mjs` uses bounded built-in
Node gzip decompression and an in-memory tar reader, not `tar -x` on untrusted
paths. Compressed size <=16 MiB, expanded size <=32 MiB, <=128 regular members,
manifest <=64 KiB, each member <=16 MiB. It verifies tar checksums/zero padding,
unique canonical mozhi/ paths, schema/package/version, every manifest size/hash,
exact architecture-specific ELF, and the four required complete original notices.
Links, traversal, absolute paths, directory/device entries, sparse/PAX/GNU
extension records, duplicate entries, unexpected files and mismatched manifests
are rejected. These intentionally strict archives match the existing official
packaging; a general-purpose tarball is not automatically a valid Mozhi release.

## Installer transaction

The strict existing JSON decoder accepts the additive archive/executable fields;
it still decodes legacy metadata for compatibility tooling, but installation
requires a tar.gz entry and both identities. An unavailable archive fails without
replacing an existing installation; there is no `.bin` or static-site fallback.

Only after HTTPS + compressed size + SHA256 checks does a time-limited,
file-size-limited `tar -xzOf` write the single fixed member
`mozhi/<detected-architecture>/bin/mz` to a new file in the private preflight dir.
It never extracts archive filesystem paths/links/modes/ownership. TAR_OPTIONS
and GZIP environment overrides are unset for this operation. The output must
match the separate executable size/hash and ELF architecture before chmod or
execution. Exact version and smoke checks still precede any active-link change.

Existing ownership checks, locking, receipt validation, interruption recovery
and atomic rollback are retained. Receipts continue to pin installed executable
bytes; metadata_sha256 pins the entire metadata, including the archive identity.
Full legal notices are retained in the managed installation's LICENSE.

## Evidence and remaining gate

Local distribution suite **40/40 pass**, no skips, using the real immutable
x86_64 archive for fresh installation, reinstall, bad compressed/inner checksums,
invalid archives, wrong runtime versions and interrupted transaction recovery.
Tests also cover both original archive pins, parser decompression bounds,
path/link/extension/duplicate attacks, actual SDK private archive upload/publish/
streaming and same-executable legacy migration with unchanged old download bytes.
Client tests prove it uploads gzip bytes and refuses raw .bin before networking.
Production build/typecheck and 12/12 static export tests pass; formatting passes.
Updated CI at commit `6757caf` passed on native ARM64 and x86_64, including
actual archive-based shell setup on each CPU:
https://github.com/crossberry-in/mozhi/actions/runs/46825809465
The live preview readiness job also passed **in this run**. Website CI passed:
https://github.com/crossberry-in/mozhi/actions/runs/46825809464
This is not an actual NxDB archive upload/download certification: live release
write/publication and native remote-download jobs were skipped as intended.

**Not deployed or uploaded to production.** PR15's live NxDB CAS/cleanup gate is
not yet demonstrated stable (CAS-VALIDATION.md). An initial pass was followed by
multiple failed runs, then this archive revision passed. This latest isolated
success does not establish the root cause or sustained provider reliability.
Do not claim archive availability, force a merge, bypass health or blindly
republish a release while this gate fails. After resolution: deploy verified
preview, run explicit archive attachment/publication, test actual NxDB tar.gz
and native shell install on both CPUs, then promote and repeat read-only live
validation. A read-only archive verifier is not evidence until it actually runs.

### Explicit deployment/upload attempt after user approval

Pre-deployment run 46827211013 at `d5c5641` passed both native suites and exact
preview installer byte delivery, but failed live atomicity: **7 or 8 valid unique
RETURNING winners out of 8 contenders with persisted revision 1**. Production
merge/deployment and archive upload/publication were therefore not started.
This is a real-provider CAS contract violation, not merely an unverified counter
hypothesis. Full request IDs and evidence are in CAS-VALIDATION.md. The archive
implementation remains ready for provider-side repair and a new successful gate;
no archive artifact, original executable, checksum or existing production release
was replaced. The updated local suite is 41/41 without skips.
