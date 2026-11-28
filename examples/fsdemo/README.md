# fsdemo: source filesystem package + optional native tool

Named `fsdemo` because `fs` is the built-in filesystem module. Source imports
wrap that built-in; they do **not** load machine code. The optional numeric
executable prints `42`, demonstrating the binary package lifecycle independently.
Filesystem imports are not yet supported by the numeric native compiler.

Keep `package.toml` and `mozhi.toml` synchronized.

```sh
mz --no-ai test
# Requires a separately built mozhi-fast and a host C compiler:
export MOZHI_FAST_BIN=/absolute/path/to/mozhi-fast
mz pkg build . --native
./dist/release/fsdemo-tool
mz install ./fsdemo.mz.pkg.zip --local
```

A consumer can then use:

```mozhi
import helper from "fsdemo"
echo(helper.roundtrip("example.txt", "hello"))
helper.remove("example.txt")
```

## Live nxc verification

The manual **Verify nxc filesystem package** workflow installs the live
`https://nxmirror.netlify.app/install.sh` installer, scaffolds `nxc pkg create
fsdemo` in a temporary directory, overlays this example, and runs
`tests/nxc_fs_integration.py`. It downloads the published npm CLI, builds the
native compiler from this checkout, builds a real Linux ELF, and checks both
source imports and installed executable execution.

For a local run with `nxc`, `mz`, and `MOZHI_FAST_BIN` already configured:

```sh
NXC_TEST_OUTPUT="$(mktemp -d)" python3 tests/nxc_fs_integration.py
```

The nxc install test uses a local HTTP registry serving the new tarball and checks
its SHA-256 and `nx_modules/mz-lock.json`. It needs no account, does not publish
anything, and does not test a live cloud publication. Workflow artifacts contain
the package tarball, local mz zip, binary, consumer, and verification report.
Binaries are specific to the runner's Linux architecture and libc.

## Deploy to the test registry

Add `NXC_TOKEN` as an **Actions environment secret** in the repository's `Mz`
environment. Credentials are never committed. Then explicitly dispatch:

```sh
gh workflow run release.yml --ref arena/5489fe5b-mozhi \
  -f version=v3.9.0 -f component=nxc-publish
```

This first builds and verifies locally, publishes `fsdemo@0.1.0` using the
secret's account, then anonymously downloads that exact version from NxMirror.
It checks the installed source import and optional Linux x64 binary. A successful
run uploads `live-verification.json` alongside the package artifacts. Versions
are immutable: a duplicate publication fails rather than overwriting anything.
For a new release, deliberately update both manifests and the verification
scripts' pinned version before publishing again. Do not use `nxc-publish` for
verification-only runs; `component=nxc-fs` never publishes.
