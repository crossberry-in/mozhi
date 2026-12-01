# Mozhi 3.12.0 Universal Build System — implementation report

## Outcome

Read the attached master specification and implemented a working **phase-1 MZX
package core**, plus its CLI build/run/inspect/verify integration. Native
workspace/compiler/runtime development versions are now **3.12.0**, as explicitly
requested. This supersedes the earlier 3.11-only development constraint.

**The complete seven-language, five-platform universal system is not complete.**
Foreign adapters/imports, generalized FFI, embedded Python, WASM/WASI runtime,
dependency resolution, native multi-artifact selection, multi-target build/link,
cache and signatures are not implemented. Their design and interfaces are in
[UNIVERSAL_312_DESIGN.md](UNIVERSAL_312_DESIGN.md), clearly marked proposed. The
exact implemented binary layout is in
[UNIVERSAL_312_FORMAT.md](UNIVERSAL_312_FORMAT.md).

No commit, push, PR, workflow dispatch, package publication or deployment was
performed. Pre-existing uncommitted stdin/optimization/docs/installer work was
preserved. Published 3.11.0 artifacts remain unchanged and immutable.

## Architecture changes

- `compiler/mzx/src/package.rs`: deterministic custom package 2.0 writer/reader,
  bounded manifest, single scalar-MIR artifact index, SHA256 integrity, strict
  versions/profile/ranges/target checks and inner MIR verification. Nothing is
  extracted to disk or dynamically loaded.
- `compiler/mzx/src/sha256.rs`: bounded-input SHA256 implementation with published
  test vectors and independent Python hashlib crosschecks. This is an integrity
  mechanism, not signing/authentication or reviewed cryptographic certification.
- `compiler/mzx/src/lib.rs`: new `decode_program` dispatcher without weakening
  legacy `decode`. MIR 1.0 encoder and golden bytes are unchanged.
- `compiler/main/src/main.rs`: direct `mz app.mzx` invocation, explicit package
  and host-bin format options, supported-mode validation, package-aware
  run/check/inspect/verify, non-executing marked-ELF inspect/verify.
- `compiler/main/src/project.rs`: supports `mz.toml` as a filename alias for the
  existing strict scalar schema, retaining `mozhi.toml`; both at once is an error.
  The master document's full manifest schema is **not** accepted yet.
- `compiler/main/src/standalone.rs`: existing embedded-image decoder exposed
  within the CLI crate for inspection. Standalone container/JIT behavior unchanged.
- `compiler/main/src/help.rs`: embeds the new accurate `universal` help topic.

The package stores architecture-independent MIR data, but execution still uses
the existing Linux x86_64/AArch64 native JIT. `--mode portable` in this phase
**does not mean WASM or support for arbitrary OSes**. No foreign-language runtime
replaces Mozhi. Scalar runtime ABI 1 stays intact; proposed `mz-abi-v1` is separate
and not implemented. Existing W^X and ARM icache logic were not changed.

## Changed files for this task

Version declarations: `Cargo.toml`, `Cargo.lock`,
`compiler/{main,frontend,mir,mzx,optimizer}/Cargo.toml`,
`compiler/backend/native/Cargo.toml`, `runtime/engine/Cargo.toml`.
The older npm/C interpreter distribution and installer compatibility versions
were deliberately not silently relabeled to 3.12.

Implementation: the seven Rust files described above plus new package/hash
modules. Test/CI integration:

- New `tests/universal312_test.py` (19 tests).
- `tests/native311_test.py` and `tests/native311_standalone_test.py` accept an
  explicit `MOZHI_EXPECT_VERSION` for reused compatibility tests; the default
  remains 3.11.0 for historical use, not a weakened version assertion.
- New `.github/workflows/universal-312.yml`: pinned Rust 1.85.0 native x64/ARM64
  non-publishing tests; authored and YAML-parsed, not dispatched.
- `.github/workflows/native-311.yml`: detects the actual native development
  version for compatibility tests; skips 3.11-only npm/deb package staging on
  newer binaries rather than mislabeling them.
- `.github/workflows/mz-installer.yml`: explicitly refuses a newer-than-3.11
  source version before building/staging/publishing. The existing installer does
  not support 3.12 and must not publish a 3.12 binary as `admin/mozhi@3.11.0`.

Docs: new design, exact wire format, this report,
`docs/native312/{universal.md,validation.json}`, new README development status,
and a version-scope note in inherited `docs/native311/index.md`. Historical
version-specific guides/reports are retained rather than rewritten as if their
past tests/releases were 3.12.

## Working command examples

```sh
mz --version  # Mozhi 3.12.0 (experimental native)
mz run app.mz
mz build app.mz --format mzx --mode portable -o app.mzx
mz inspect app.mzx
mz verify app.mzx
mz app.mzx
mz run app.mzx
mz build app.mzx --format bin --mode native -o app
./app
mz inspect app
mz verify app
mz build - --format mzx -o app.mzx < app.mz
mz help universal
```

No new format flag: default `mz build app.mz` remains legacy MIR 1.0. It is still
run with `mz run app.mzx` or the new shorthand, not `./app.mzx`. No `chmod`
conversion of MIR to ELF is implied. Bin output embeds the existing lazy JIT,
**not AOT**. It runs without original source or an installed Mozhi/compiler,
but requires the target's Linux loader/system libraries and JIT permission.
No new standalone dependency certification is claimed.

Unsupported `--format all`, package native/both modes, any --target, foreign
imports and unknown config tables fail before producing successful-looking
outputs. CLI options follow explicit input, or omit input to use the manifest
entry. Default output naming remains the legacy input-derived names; `-o` gives
build-directory names. Package names are bounded ASCII labels, not paths.

## Security and compatibility

Package total size <=16 MiB, bounded UTF-8 manifest, exactly one canonical
artifact, checked offsets/counts, no compression/extensions and two-level SHA256.
No native module loading, dependency scripts, HTTP access, extraction or package
initialization occurs. Whole-file hash includes header/index/manifest/payload;
reserved fields and exact lengths are validated. Checksums do not authorize
execution: a malicious publisher can recompute them. The inner legacy MIR
still passes its CRC/count/type/CFG/initialization verification before Engine
construction. Rejecting corrupted packages is not a native-code sandbox.

Inspect/verify are non-executing. Standalone inspection validates marked ELF and
embedded MIR, not all machine-code integrity or system dynamic dependencies.
Existing atomic output writing, no input overwrite/no output symlink protections,
source/metadata budgets, runtime fuel/depth/output/JIT code limits remain active.
No precise wall-time or native foreign isolation guarantee has been added.

Old readers reject package major 2; new readers accept old MIR unchanged.
No scalar runtime ABI migration, VM fallback, Node/Python execution dependency or
source-code requirement was introduced for using the compiled CLI.

## Executed tests — native Linux x86_64

Local developer compiler: Rust/Cargo **1.100.1**, SHA256-verified PyPI toolchain
wheels stored only under ignored build output; system cc/GNU BFD linker. No new
third-party crate dependency was added. Builds/tests use `--offline --locked`.
The pinned Rust 1.85.0 workflow has **not** been executed for these changes.

| Check | Actual result |
| --- | --- |
| Rust workspace/all-targets | **52 passed, 0 failed, 1 existing ignored** (optional supplied ARM ELF layout fixture) |
| New universal CLI suite | **19 passed**, including 300 seeded non-executing package mutation probes and 130 SHA256 padding-length crosschecks |
| Existing stdin suite | **21 passed, 0 skipped** |
| Existing native integration with isolated C reference | **26 passed, 0 skipped** |
| Existing standalone/strip suite | **6 passed** with `MOZHI_EXPECT_VERSION=3.12.0` |
| Existing offline docs/example suite | **2 passed**; legacy help bytes and supported scalar examples preserved |
| Source/MIR mutation smoke | **1,000 cases completed**, seed 312, 6 valid inputs; no crash, not coverage-guided fuzz certification |
| Existing native syscall trace | **5 modes passed**, no child process and no W+X mapping attempts; expected RW->RX JIT transitions |
| Workflow YAML syntax | New/adjusted workflows parsed locally; not runner validation |
| Diff whitespace | `git diff --check` passed |

New Rust package tests cover deterministic roundtrip, old-reader rejection,
every byte mutation and truncation of a fixture, rechecksummed malicious counts/
offsets/targets/flags, invalid names, size bounds and corrupt inner MIR after
repairing both outer digests. SHA256 vectors include empty/abc/long input,
split boundaries and one million `a` bytes. Python hashlib checks both whole-file
and per-artifact digests and varying payload lengths independently.

New end-to-end tests cover source/build/package run, shorthand, inspect/verify,
stdin, legacy golden identity, offline help/example execution, host standalone
source independence, non-executing binary inspection, mz.toml alias/ambiguity,
unsupported modes/foreign source, resource limits/JSON errors, output overwrite
and symlink refusal, corruption, rehashed structural attacks and mutations.

The C reference is built into isolated ignored
`interpreter/build/universal312-reference` using source-only/no-DB flags. It is a
test oracle, never a fallback used by native Mozhi. Initial historical standalone
suite failure was its hardcoded 3.11 version assertion; explicit version parameter
was added, and the final six tests pass without weakening runtime checks.

**Not run:** ARM64 hardware, ARM cross-build/emulation, Windows/macOS execution,
WASM, foreign adapters, Python bundling, sanitizer run, full release/npm/deb/NXC
packaging gates. Earlier ARM results belong to earlier 3.11 commits, not this
new 3.12 work. New CI jobs provide a future native execution gate only.

No performance claim or speed benchmark is made for this package phase.
SHA256 and verification add necessary bounded work; performance tuning must keep
integrity and semantic validation. Previously measured 3.11 optimization results
must not be presented as 3.12 universal-system measurements.

Machine-readable counts/status are in
[docs/native312/validation.json](native312/validation.json). Build logs and binary
tools under ignored `interpreter/build/universal312/` are disposable; no large
binaries or vendored developer toolchains were added to source control.

## Remaining phases and release status

Phase 1 is a deliberately restricted working core, not complete universal
acceptance. Next: dynamic value/module foundation plus bounded foreign ABI,
export registration and one tested C adapter; then independent C++/Rust/Go/Zig,
embedded Python worker/dependency closure, WASM/WASI, multi-target builds,
selection/fallback loader, generalized standalone bundling, caching/signatures,
security hardening and actual cross-platform tests. See the full engineering
specification for ownership, adapter contracts, manifest/lockfile proposal,
loader rules, target mapping, security and testing/rollout requirements.

The installer remains 3.11-compatible and deliberately blocked from relabeling
3.12 artifacts. No new npm/NXC package or GitHub release exists for this task.
Do not update the installed runtime or claim the user's multi-language example
works until its missing phases and release gates are implemented and passed.
