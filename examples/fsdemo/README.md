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
