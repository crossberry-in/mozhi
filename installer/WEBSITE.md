# Compiled website installer 0.2.0 — native Mozhi 3.12.0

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
CGO_ENABLED=0 GOOS=linux GOARCH=amd64 go build -tags website -trimpath -ldflags='-s -w -buildid=' -o mz-installer .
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
including old distributions, fail closed; no automatic 3.10/3.11 migration.
`update` requires a valid managed installation and reinstalls the approved 3.12.
`status` and `uninstall` use local receipts and do not download anything. Future
versions need an explicit compatibility/receipt migration policy, not version
string substitution.

The release is experimental native scalar/JIT/MZX package core only. It does not
provide full npm interpreter language/API compatibility, foreign adapters, WASM,
AOT or a complete universal system. Original release and third-party terms are
retained. Published 3.11 artifacts and their registry entries remain untouched.
