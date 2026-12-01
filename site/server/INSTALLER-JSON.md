# Installer JSON parsing without jq

The complete, self-contained public entrypoint is `site/public/install.sh`,
served at `/install.sh`. No second script or parser is downloaded. The existing
prerequisite command list is unchanged except for removing `jq`: no awk, Python,
Node.js, Perl, Ruby, compiler or new executable is required by the installer.

## Parsing and validation

A schema-specific recursive-descent parser runs in POSIX shell. Existing `od`
and `tr` prerequisites produce a decimal byte stream; shell builtins consume it.
It never uses `eval`, `source`, shell code derived from JSON, or regex extraction
of JSON. Regular expressions are used only on already-decoded scalar values.

- The entire document must parse, including trailing input. Only JSON whitespace
  is allowed. Objects reject duplicate decoded keys, including escaped aliases.
- Strings implement all JSON escapes and UTF-16 surrogate pairs. Raw UTF-8 must
  be canonical and within U+10FFFF, excluding surrogate encodings. Embedded NUL
  is explicitly unsupported and rejected, never silently dropped by the shell.
- Unknown fields, missing mandatory fields, wrong container/scalar types, invalid
  numbers, trailing commas, invalid escapes and malformed literals fail closed.
- Metadata is bounded to 98,304 bytes, receipts/journals to 4,096 bytes, nesting
  to eight levels, and optional CPU/name arrays to the two supported targets.
- Published status, bounded three-component semver, both allowed CPU names,
  architecture-bound filenames/relative URLs, exact version-bound URLs, lowercase
  SHA256, integer byte bounds, smoke mode and glibc 2.34 are checked. Optional
  architecture/name arrays, when present, must agree with the files object.
- License notices must be a nonempty string; decoded bytes, including Unicode
  and trailing newlines, are preserved. As before, LICENSE gets one final newline.
- Metadata accepts the existing API shape; no release API response was changed.

Receipts and recovery journals use the same strict decoder. Generated JSON uses
only validated safe ASCII scalar fields and fixed `printf` templates. Receipts
retain binary, metadata and license hashes, version, architecture and size.
Verification also checks the generation/version relationship and actual size.

Directory ownership/mode and foreign-link checks, lock handling, recovery before
network, SHA256/ELF/version/smoke checks before execution and before activation,
private staging, journaling and atomic symlink replacement are retained.

## Tests and scope

Run from `site/` on the matching native CPU:

```sh
MOZHI_SHELL_TEST_ARCHIVE=public/install/mozhi-3.12.0-linux-x86_64.tar.gz npm run test:distribution
# On native ARM64:
MOZHI_SHELL_TEST_ARCHIVE=public/install/mozhi-3.12.0-linux-aarch64.tar.gz npm run test:distribution
```

`install-json.test.mjs` tests malformed/duplicate/type/value mutations, JSON
escapes, UTF-8 boundaries, surrogate handling and full 32 KiB notices.
`install-shell.test.mjs` restricts PATH to the original prerequisites minus jq,
with no JSON language runtime in PATH. Its absolute-Node curl fixture is trusted
**test transport only**, not an installer dependency or downloaded helper.

Native installer tests use unmodified, SHA256-pinned real Mozhi 3.12.0 archives
for fresh install, managed reinstall, wrong-version/checksum preservation,
receipt hashes/tampering, malformed metadata/journal refusal, interruption
recovery and subsequent successful lock reacquisition. A separately labeled,
locally compiled native ELF **0.0.1 transaction fixture** tests an actual
version-changing managed upgrade to the real 3.12.0 bytes while retaining the
previous generation. That synthetic fixture is never uploaded or published and
is not represented as a previous official Mozhi release. A compiler is a test
prerequisite only. The CI matrix uses Ubuntu 24.04 x86_64 and Ubuntu 24.04 ARM64,
not emulation or a cross-build-only result.

These use a local transport fixture, so they do not assert that the separately
reported production NxDB concurrent-CAS failure is fixed. Old installer-owner
migration remains outside this change; foreign/legacy installations still fail
safely without being adopted or modified.

## Recorded validation

- Source `966c8aa`: local native x86_64 distribution suite **18/18**, none skipped;
  build/typecheck/format passed, static export suite **12/12**.
- https://github.com/crossberry-in/mozhi/actions/runs/46618846435 — both native
  Ubuntu 24.04 x86_64 and ARM64 jobs passed the full distribution suite and build.
  No publication ran (`release_312=false`).
- https://github.com/crossberry-in/mozhi/actions/runs/46618850228 — both native
  targets and PR14 live preview readiness passed.
- Website/browser run 46618850130 passed. The four pre-existing unrelated C++
  interpreter checks still fail; no compiler/runtime source was changed.

The optional manual `verify_installer=true` check compares the complete deployed
`/install.sh` bytes against the checked-out source without installing anything
or writing to the release API. Set `release_origin` to the deployment being
verified. It is independent of NxDB readiness.
