# Native lexer implementation and release process

This file and `native/` stay in the Mozhi repository. The binary release stager
uses an explicit file allowlist, never recursively packages this directory.
Only the small `src/mod.mz` metadata module is distributed as Mozhi source;
there is currently no executable-as-module import ABI.

## Verified release — 2026-11-27

Published **admin/mozhi-lexer@0.1.0** in
[successful run 46045027492](https://github.com/crossberry-in/mozhi/actions/runs/46045027492).
The registry independently reports archive SHA-256
`ed5ce11683eba73427792520d4bcc93848bdd0abd861e9732732dfadf204b9ed`
and compressed size 386,643 bytes. The workflow's
`mozhi-lexer-linux-x64-arm64` artifact includes binary archives and the detailed
`lexer-release.json` verification report.

Verification passed: 28 Rust tests (including the deterministic corpus),
11 black-box CLI tests on each architecture before publishing and again after
anonymous installation, package metadata imports, executable SHA-256 comparison,
and exact distributed-file allowlist auditing. The initial build attempt failed
before publication; explicitly installing `libc6-dev-arm64-cross` fixed cross-linking.
ARM64 execution used QEMU, not a physical Android device.

Implementation count: **1,106 nonblank, non-line-comment Rust lines**, excluding
embedded `#[cfg(test)]` code. Total `native/src/*.rs` size is 1,257 lines;
the separate Rust integration tests and Python tests are additional.

## Build and test

Rust 1.85.0, no third-party crates, no npm runtime dependencies for the binary:

```sh
cargo fmt --manifest-path pkgs/lexer/native/Cargo.toml -- --check
cargo clippy --offline --manifest-path pkgs/lexer/native/Cargo.toml --all-targets -- -D warnings
cargo test --offline --manifest-path pkgs/lexer/native/Cargo.toml
cargo build --offline --release --manifest-path pkgs/lexer/native/Cargo.toml
MOZHI_LEXER_BIN="$PWD/pkgs/lexer/native/target/release/mozhi-lexer" \
  python3 tests/lexer_binary_test.py
```

The implementation has over 1,000 nonblank, non-line-comment Rust source lines,
not counting the separate `native/tests/lexer.rs`, Python black-box tests or
release tooling. The workflow measures this. Code organization:

- `cursor.rs`: UTF-8 cursor, CR/LF handling, source slicing.
- `model.rs`: source positions, spans, tokens, diagnostics, limits, token tables.
- `scanner.rs`: dispatch, nested comments, identifiers, recovery and limits.
- `numbers.rs`: radix literals, separators, decimals and exponent validation.
- `strings.rs`: quoted/raw strings, escape decoding, Unicode validation.
- `json.rs`: deterministic JSON/NDJSON/table encoders and JSON escaping.
- `main.rs`: bounded file/stdin input, arguments, diagnostics and exit semantics.

No generated padding, TODO-only packages, unimplemented token branches, custom
cryptography, or claims that the tool evaluates/compiles code. Extensions beyond
Mozhi 3.9.0's runtime lexer are explicitly documented in the public README.

## Explicit release

```sh
gh workflow run release.yml --ref arena/5489fe5b-mozhi -f component=lexer-check
# Registry write; requires NXC_TOKEN in the Mz Actions environment:
gh workflow run release.yml --ref arena/5489fe5b-mozhi -f component=lexer-publish
```

Both modes run Rust tests, build Linux glibc x64/ARM64 ELFs, test both architectures
(ARM64 using QEMU), test the metadata module, build/install a local package,
verify SHA-256 digests, and audit every distributed filename. Publish mode logs
into nxc using the Actions secret, publishes the staged package, performs a
fresh anonymous exact-version install, and repeats the executable tests and
content audit. Reports and binary archives are uploaded as workflow artifacts.
The distributed archives must not contain Rust source, Cargo manifests, native
unit tests, this document, build paths, caches, credentials or this repository's
release scripts. A metadata-only .mz import is tested separately from binary use.

The workflow is manual. Existing `0.1.0` releases are immutable. On a bug before
publication, fix and rerun; on a bug after publication, update both package
manifests, Cargo version, metadata module/tests, black-box version assertion and
public documentation to a new version, then test and publish again. Never try to
overwrite an existing version or conceal a failed verification.

## Not implemented by this release

Parser/AST, semantic analysis, bytecode, VM, code generation, interpolation
expression parsing, a full Unicode XID implementation, LSP, Windows/macOS/musl
binaries, Android Bionic binaries, and a runtime-native module ABI are separate
projects. This is the first substantial package of the larger requested catalog,
not a claim that 500 packages now exist.
