# Compiled website installer 0.3.1 — native Mozhi 3.12.0

The official user installation entry is https://cbmz.netlify.app/install.
Only compiled Linux x86_64 and ARM64 installers are served there. This source
directory is not a public website asset.

The default Go build remains the historical NXC 3.11 installer, without relabeling
or changing its existing release. `go build -tags website` selects the separate
home-only 3.12 command and pinned official website release provider. Shared strict
archive parsing, receipt ownership, staging, flock locking, atomic activation,
version/program verification and recovery journal logic are reused. Versioned
generation validation derives from the selected build's language version.

Build requirements: Go 1.24.3; standard library only. User downloads need no Go,
Node, Python, shell script or source checkout. Build with:

```
CGO_ENABLED=0 GOOS=linux GOARCH=amd64 go build -tags website -buildvcs=false -trimpath -ldflags='-s -w -buildid=' -o mz-installer .
```

`GOARCH=arm64` makes the other executable, but does not count as native testing.
The release workflow tests the real runtime and installer natively on separate
Ubuntu 24.04 x86_64/ARM64 runners, including race/security tests, actual runtime
installation, program execution, reinstallation, status and uninstall.

`scripts/website_release.py` packages actual natively tested runtimes into
per-architecture archives containing compiled mz, original terms and required
notices/docs. It calculates archive/member hashes and generates
`website-release.json`, embedded in the installer. Missing or invalid pins stop
installation. URLs and hashes must name actual immutable approved artifacts.
The publication process waits for both native installer jobs; no source, test
fixture, Go toolchain or shell script is uploaded as an installer asset.

The website build pins the installers themselves and validates bytes/ELF before
export. Commands validate the selected installer before execution; the installer
then validates its pinned runtime before archive parsing or execution. HTTPS
verification remains enabled. Only the official HTTPS website origin and release path are allowed; no credential, mirror, insecure
TLS, arbitrary version or user URL option is exposed. Bytes/size are bounded.
Checksums relative to a trusted publisher are not signatures or a sandbox.

Always uses HOME/.local/bin/mz and HOME/.local/share/mozhi-native. No privilege
elevation, system installation, shell execution or shell-profile mutation.
The compiled program reports PATH guidance. Existing unrelated mz commands,
except verified website-v1 3.10 installations, fail closed. Website-v1 migration
validates the exact ownership marker, receipt, original pinned binary/license
SHA256 and architecture; 3.11 NXC installations are not adopted.
`install`, `update` and `migrate` recognize verified website-v1 installations.
A staged release is verified before atomically replacing the exact legacy link.
The old release is retained permanently, with journal rollback on failure.
A native-flock plus legacy-mkdir lock coordinates both installer formats.
`migrate` is a no-op on a verified native install; repeated already-current
updates do not replace links or create additional releases.
`status` uses local receipts, identifies both layouts and reports type, version,
CPU, path, ownership, integrity and approved update availability. Legacy binaries
are never executed for detection/status. `uninstall` removes only the new native
installation, retaining legacy files and unrelated settings. Future
versions need an explicit compatibility/receipt migration policy, not version
string substitution.

The release is experimental native scalar/JIT/MZX package core only. It does not
provide full npm interpreter language/API compatibility, foreign adapters, WASM,
AOT or a complete universal system. Original release and third-party terms are
retained. Published 3.11 artifacts and their registry entries remain untouched.

## Compiled updater dispatch

The website build copies the exact running installer from `/proc/self/exe` into
the verified generation as `bin/mz`, retaining the unchanged original runtime as
`bin/mz-runtime`. Both hashes are in the receipt. A call named `mz` verifies its
receipt, then direct-execs the runtime with the original arguments. Only `mz update`
execs the verified dispatcher in installer mode for the same user-managed root.
No shell, source compilation or compiler behavior change is involved. The old
0.2 raw-runtime layout is still recognized; it gets the dispatcher only on update.
The native runtime archives and their version/checksums remain unchanged.

Migration switches a 3.10 interpreter installation to the experimental 3.12 native
profile; their language features are different. The original binary remains
usable by its retained release path. No old profile blocks or release files are
automatically deleted. Unknown old versions, modified receipts/content, unsafe
permissions/paths and foreign links fail closed. Same-UID hostile races and
exhaustive power-loss certification remain outside the guarantee. Interrupted
pre-journal legacy locks require manual inspection, never blind removal.

## 0.3.1 transaction and version verification correction

The whole archive is downloaded to a private bounded temporary file and pinned
SHA256 is checked before parsing/execution. The selected executable's member
SHA256 and ELF machine are verified, then the **raw runtime** runs `--version`
and the real smoke program in temporary storage. Executable preflight uses a
private sibling on the destination filesystem, not a potentially noexec `/tmp`. Only successful preflight may
create a native-store lock, ownership marker or versioned release directory.

The candidate receives its exact runtime/dispatcher hashes and a recovery journal.
The installed candidate is receipt-checked and execution-verified **before** the
active `current` or user-bin symlinks change. Version/program failures remove the
candidate and new empty ownership metadata, release locks and leave the active
native/legacy links unchanged. A retained flock inode is coordination, not an
installed runtime; unlinking live flock inodes is unsafe. Legacy binary, receipt,
license, directories and PATH blocks are never removed. Interrupted journaled
candidates are removed only after content verification on recovery. Tampered or
foreign content blocks cleanup rather than deleting user data.

Version comparison is against the resolved pinned manifest version. Supported
anchored product forms include `Mozhi 3.12.0 (experimental native)`, `Mozhi
v3.12.0`, and `Mozhi version 3.12.0` (also stderr-only version commands). Successful
exit is required; arbitrary substring matching, missing versions and different
versions are rejected. Diagnostics show expected/actual, bounded quoted stdout
and stderr and the execution error. No checks are bypassed. SIGINT/SIGTERM cancel
network/runtime commands and unwind ordinary cleanup; SIGKILL/power loss cannot
run deferred cleanup, so journals and explicit incomplete/interrupted status are
used instead of claiming an installed runtime.

`status` separates installation state, release version, architecture, binary
location, SHA256 integrity and runtime verification. An empty native store is
reported as incomplete/no active installation, never installed. Legacy status
remains integrity-only (no old-runtime execution).

Native gates rebuild reproducibly with Go 1.24.3 / `-buildvcs=false`, compare the
builds byte-for-byte with the download binaries, and validate SHA256SUMS. Both
real hardware targets run correct/wrong/empty/nonzero version, invalid ELF,
wrong-architecture, archive SHA mismatch, cancellation, preactivation ordering,
interrupted-candidate recovery and retained-legacy migration tests. Compiled CLI
test doubles only exercise verifier failure paths; unchanged real Mozhi archives
and the exact published dispatchers exercise runtime/installer integration.
