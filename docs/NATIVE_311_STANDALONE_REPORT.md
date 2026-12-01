# Mozhi 3.11.0 standalone stripping fix

## Root cause and executed reproduction

The old builder appended raw MZX plus a 24-byte `MZEMBED` footer after the ELF
image. GNU strip rewrote the ELF and discarded this unreferenced overlay. The
old loader interpreted the missing footer as an ordinary CLI binary, so no
arguments produced usage instead of running the program. Locally reproduced:
Hello/42 before strip; CLI usage after strip. This is not evidence of an
ARM-specific JIT initialization bug.

## Implementation

- `compiler/main/src/standalone.rs`: bounded ELF64 little-endian x86_64/AArch64
  container builder/loader; read-only loadable `.mozhi.mode` dispatch marker;
  raw MZX in a non-debug `.mozhi.mzx` PROGBITS section. Marker mode has a
  complement check and reserved-byte/version checks. ELF sections, sizes, names,
  duplicate sections and payload validation are bounded. ASan's zero-filled
  launch-section padding is supported without reading live poisoned redzones.
- `compiler/main/src/main.rs`: standalone dispatch is the first action in main,
  before even UTF-8 argument decoding. The dedicated entry decodes MZX, creates
  the existing engine and runs it; malformed marked programs exit 1 rather than
  falling through to CLI. Builder preserves program headers, ELF entry and
  segment permissions. No external compiler, linker or objcopy invocation.
- `tests/native311_standalone_test.py`: actual execution, deleted source,
  unrelated/invalid arguments, strip variants/repeated stripping, stripped CLI
  builds, removed payload, invalid CRC/metadata/mode, ELF/security properties.
- Integration regression now corrupts the MZX section instead of an obsolete
  trailer. Offline help embeds `docs/native311/standalone.md` (alias `strip`),
  with example, output, migration and limitations. Build/index/native docs and
  the native x64/ARM64 Actions matrix include the new behavior/suite.

Version stays exactly **3.11.0**. MZX **1.0** and runtime ABI **1** are unchanged.
This embeds the existing lazy JIT runtime; it is **not AOT** or a new JS engine.

## Executed local validation

Linux x86_64, Rust 1.85.0, release build:

| Check | Result |
| --- | --- |
| Offline locked release CLI + shared engine build | passed |
| Workspace/all-targets Rust tests | 33 passed; optional ARM ELF fixture test ignored by default |
| Native integration including 3.10 reference differential cases | 26/26 passed |
| Embedded docs and executable examples | 2/2 passed |
| New standalone execution/strip regressions | 6/6 passed |
| Packaging/clean offline installation tests | 6/6 passed |
| Bounded mutation smoke (seed 311; not coverage guided) | 2,000 completed |
| Runtime tracing (version/help/source/MZX/standalone) | one initial exec each, zero child processes, zero RWX attempts |
| ASan CLI unit tests (prebuilt standard library) | 4/4 passed |
| ASan standalone execution/strip tests | 6/6 passed |

All no-argument/deleted-source/stripped Hello cases print exactly:

```text
Hello from ARM64!
42
```

and exit 0. This output text does **not** establish ARM execution.

A real AArch64 ELF was cross-compiled with Rust/zigbuild; its container round
trip decoded the expected program on the x86_64 host. ELF is AArch64 PIE with
RW/non-executable GNU_STACK, GNU_RELRO and BIND_NOW. This is compilation/layout
verification only, **not ARM execution**. Actual native ARM CI now passes on the exact fix commit (see below), independently
of this host-side layout check.

## Limits and unsuccessful checks

GNU strip (default/all/debug/unneeded) is the supported stripping contract.
LLVM objcopy --strip-all was tried on the cross-built ARM container and removed
its non-allocated payload; that tool is unsupported and the marked output
correctly fails payload validation. Zig 0.13 objcopy rejected the ARM ELF.
These checks are not counted as passes. Generic host GNU strip with explicit
elf64-little target resets e_machine and is not native ARM validation either.

Runtime still requires the target system loader/libraries, readable own
executable and JIT memory permission. ELF section deletion/sstrip, explicit
payload removal and arbitrary packers are unsupported. CRC is not authentication.
Already stripped old overlays have lost their program and must be rebuilt.
No npm publication or GitHub release has been performed for this fix.

## Native CI evidence and installation

Tested source commit: `fab6ce83afac905a8572b8b11e79bb835ed02245`.
[Actions run 46165782466](https://github.com/crossberry-in/mozhi/actions/runs/46165782466)
completed successfully. GitHub's job/step API reports:

| Job | Job ID | Result |
| --- | --- | --- |
| Native Ubuntu 24.04 x86_64 | 141042873434 | success |
| Native Ubuntu 24.04 ARM64 | 141042873607 | success |
| Rebuilt-stdlib ThreadSanitizer engine/library suite | 141042873570 | success |
| Rebuilt-stdlib AddressSanitizer engine/library suite | 141042873704 | success |

Both native jobs passed the build/unit-test step and the integration step that
runs the six new standalone tests, integration, docs, packages and runtime trace.
The standalone suite executes no-argument Hello/42, deleted-source, GNU stripping,
repeated stripping, stripped-CLI builds and invalid-payload rejection on the
native target. Thus ARM execution is established by the new ARM runner, not by
the cross build or historical runs. Native job package staging also passed.
The sanitizer CI jobs cover engine/libraries, not the new CLI container; the CLI
ASan results above are separately executed local tests.

Job/step conclusions and artifact metadata were retrieved through the GitHub API.
Raw log downloads redirect to hosts blocked by this sandbox's outbound allowlist;
full CI test counts/console text were therefore not independently downloaded.
Consult the linked job output for raw logs. Published run artifacts (not npm
publication), with 14-day retention:

- `mozhi-3.11.0-ubuntu-24.04-arm`: artifact `15270934956`.
- `mozhi-3.11.0-ubuntu-24.04`: artifact `15270864993`.

For the user's ARM64 installation, use the ARM artifact from **this** run; older
3.11.0 artifacts predate the fix. Rebuild old standalone executables after
installing the fixed CLI. This does not change the npm registry package.

Installed the locally tested fixed x86_64 release binary as sandbox `/usr/bin/mz`
(also accessible as `/bin/mz`). Outside the repository and with PATH empty, an
installed-CLI build ran with source deleted and again after default GNU strip;
both printed the exact two expected lines and exited 0. Installed version and
embedded standalone help also passed. This does not install on the user's ARM
computer. npm publication remains withheld because the previously documented
full-release compatibility/security/provenance gates remain incomplete; no
version workaround or GitHub release was performed.
