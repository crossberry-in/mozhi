# mz-installer 0.1.0 — Mozhi 3.11.0 native installer

The separate compiled website installer 0.2.0 for native Mozhi 3.12.0 is
documented in [WEBSITE.md](WEBSITE.md). The historical NXC build and published
3.11 artifacts below are not relabeled or overwritten.

**Installer publishing candidate. `admin/mz-installer` is NOT published or confirmed
usable through `nxc install` yet.** Runtime `admin/mozhi@3.11.0` was published by
[Actions run 46174633899](https://github.com/crossberry-in/mozhi/actions/runs/46174633899)
after native x64 and ARM64 validation. This does not publish the installer or prove
the requested public UX:

```sh
nxc install admin/mz-installer
mz-installer install
mz-installer install 3.11.0
mz-installer update
mz-installer doctor
mz-installer version
mz-installer uninstall
```

The first command remains **unverified and blocked**, not a claim that this NXC
package exists or that nxc exposes its binary on PATH. NXC's native executable/
platform-selection/PATH contract must be verified before publishing installer
transport archives. Registry/package publishing endpoints are documented, but
that alone does not establish the NXC client's executable-install behavior.

## Native executable

The installer is written in Go using only its standard library. Release builds
use `CGO_ENABLED=0`; no Node, Python, JS, shell script, source checkout, C compiler
or Go toolchain is required by users of the compiled installer. System CA roots
are needed for HTTPS. The Mozhi runtime itself still needs the normal Linux
loader/glibc libraries and JIT permission; this is not AOT or full-language feature
parity. Version is exactly Mozhi **3.11.0**, installer **0.1.0** independently.

Developer build (Go 1.24+):

```sh
cd installer
CGO_ENABLED=0 go build -trimpath -ldflags='-s -w -buildid=' -o mz-installer .
go test ./...
go vet ./...
```

ARM64 build uses the same command with `GOOS=linux GOARCH=arm64`. Cross-building
is not hardware execution. Native installer binaries are not importable Mozhi
modules. New Go files do not change Cargo/workspace/runtime ABI versions.

## Platform and release resolution

- Only Linux x86_64 and AArch64; architecture comes from the compiled native
  runtime. ELF64 class, endianness, executable type and machine must match.
- Fixed official HTTPS origin `https://nxmirror.netlify.app`; no runtime registry
  override, plaintext mode, credential input or configurable insecure TLS switch.
- Documented API: `GET /api/registry/package/admin/mozhi`, public `versions[]`
  metadata, then the declared `downloadUrl` on the same HTTPS origin. Redirects
  stay on that origin, with a maximum of five and a timeout. Certificate
  verification remains enabled.
- Metadata must identify owner `admin`, name `mozhi`, public type `package`,
  version/size/SHA256. Duplicate JSON keys, excessive nesting and oversized inputs
  are rejected. Compatible stable allowlist is currently **only 3.11.0**. `update`
  can reinstall that supported release; it never migrates the language version.
- No NXC_TOKEN is read or embedded by the native installer. It is anonymous and
  never logs server response bodies or URL queries. Publishing credentials exist
  only in the separate Actions publishing process, not an end-user download.

## Integrity and payload layout

The complete compressed artifact must match registry SHA256 and exact byte size
BEFORE gzip/tar parsing, extraction or execution. SHA256 over HTTPS is integrity
relative to the trusted registry, not an independent signature or protection
against a compromised publisher/registry. No signed-release claim is made.

Mozhi's **own payload schema 1** (not an invented NXC metadata field) is:

```text
mozhi/manifest.json
mozhi/linux-x86_64/bin/mz
mozhi/linux-aarch64/bin/mz
mozhi/common/LICENSE
mozhi/common/docs/...
mozhi/common/RUST-LICENSE-...
```

The manifest identifies `admin/mozhi`, version `3.11.0`, and file paths, sizes and
SHA256. Packaging includes both targets so the installer selects locally without
inventing per-platform NXC endpoints. Archive cap 4 MiB follows documented NxMirror
cloud publishing limits; expansion cap 32 MiB, <=128 manifest files, no traversal,
symlinks, hardlinks, devices, executable hooks, duplicate paths or PAX extensions.
Only the selected target and common files are installed. `bin/mz` and all required
docs/licenses are included; no external .mzx or source file is needed for runtime
operation. Staged runtime must pass `--version` and an actual `.mz` program before
activation. It is verified again through the installed link afterward.

## Destinations, PATH and ownership

- Prefer `/bin/mz` (canonical `/usr/bin/mz` on merged-/usr Linux) with store
  `/opt/mozhi` when both are safely writable and the destination is absent or owned
  by this installer. No sudo, privilege escalation or overwriting unrelated mz.
- Otherwise use `$HOME/.local/bin/mz` and `$HOME/.local/share/mozhi`.
- `--user` forces the home destination. `--prefix /absolute/path` uses
  PREFIX/bin/mz and PREFIX/share/mozhi. Prefix/ancestor symlinks or unsafe directory
  permissions are rejected; ordinary `/bin -> /usr/bin` is explicitly resolved.
- No command can edit the calling shell's PATH. If necessary, add the reported bin
  directory yourself, e.g. `export PATH="$HOME/.local/bin:$PATH"`, then `hash -r`.
  No shell profile is silently rewritten. Existing commands may shadow this mz.
- Managed store ownership marker, receipts and exact symlink targets prevent
  adopting or deleting unrelated installations. Modified/unowned files block
  destructive operations rather than being silently removed. The executable is
  verified by version and expected program output, not just its existence.

## Transactions and rollback

A per-store Linux flock serializes mutations. Files are written in a fresh release
generation, synced, checked and execution-tested. Activation is an atomic current
symlink replacement; the bin link points through current. A synced journal records
the previous generation and newly created link before activation. Post-install
failure restores the previous current link (or removes a newly created bin link).
A subsequent install/uninstall recovers an interrupted journal conservatively.
An unsuccessful download does not change the installation. This is not a claim
of exhaustive filesystem/power-loss certification or hostile same-UID protection.

Older receipt-verified generations remain for rollback/diagnosis. Uninstall first
validates every release, then removes only the exact managed bin link and owned
release content. It intentionally retains store/.owner and store/.lock to preserve
ownership and lock-inode serialization. It never recursively removes an arbitrary
prefix, user home, unrelated `/bin` files or a modified executable. If validation
fails, inspect manually; do not delete user data to make a test pass.

## Tests and packaging

```sh
# Run with a built native Mozhi to exercise actual install/PATH/program behavior:
MOZHI_INSTALLER_TEST_MZ="$PWD/../target/release/mz" go test -v ./...
```

TLS mock tests cover both target selections, SHA failures, truncated downloads,
malformed metadata, redirects/origins, archive attacks, aliases/ownership safety,
reinstallation, rollback, journal recovery, lock exclusion, doctor and uninstall.
The ARM fixture substitutes verification of synthetic ARM ELF: it is a MOCK,
not ARM hardware execution. Run the suite natively on ARM to exercise the real
runtime there. No emulator is counted as hardware validation.

`scripts/mz_installer_package.py` stages the universal runtime and separate native
installer transport tarballs, SHA files and staging.json. The installer transports
are NOT yet verified NXC packages. `scripts/mz_nxc_publish.py` publishes ONLY the
runtime using documented `/api/auth/me` and `/api/cloud/publish`, requires admin
ownership, fails on immutable conflicts and confirms anonymous metadata. It does
not claim a live anonymous install or publish the unverified installer format.
See docs/MZ_INSTALLER_REPORT.md for executed results and remaining blockers.
