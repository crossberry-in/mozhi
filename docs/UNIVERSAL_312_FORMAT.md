# MZX package 2.0 — implemented phase-1 wire specification

Status: implemented for the Mozhi 3.12.0 development CLI. This envelope is NOT
the existing MZX MIR format 1.0. Package version and language version are separate.
No ZIP extraction, native library loading or foreign runtime invocation occurs.

## Compatibility

- Default `mz build file.mz` still writes byte-identical legacy MIR 1.0.
- Explicit `mz build file.mz --format mzx --mode portable` writes package 2.0.
- `mz run file.mzx` and `mz file.mzx` accept either format in the 3.12 CLI.
- Old 3.11 readers reject major 2; they are not silently fed executable bytes.
- `mozhi_mzx::decode` remains the strict legacy decoder.
- New `mozhi_mzx::decode_program` dispatches between 1.0 and 2.0. The experimental
  C runtime ABI still consumes legacy MIR; the CLI performs package selection.
- MIR semantics, runtime ABI 1 and standalone ELF container v2 remain unchanged.
  The proposed foreign ABI `mz-abi-v1` is a separate, unimplemented interface.

## Canonical binary layout

All integer fields are unsigned little endian unless specified otherwise.
Total file size is at most 16 MiB, including header/index. No compression,
unsigned metadata extensions, arbitrary trailing bytes or optional chunks exist
in 2.0. Unknown versions, kinds, profiles, flags and targets fail closed.

| Offset | Bytes | Meaning |
| ---: | ---: | --- |
| 0 | 4 | Magic `4d 5a 58 00` (`MZX\0`) |
| 4 | 2 | Package major = 2 |
| 6 | 2 | Package minor = 0 |
| 8 | 4 | Header size = 96 |
| 12 | 4 | Scalar runtime ABI = 1 |
| 16 | 8 | Exact total file size |
| 24 | 4 | Manifest byte length, at most 1024 |
| 28 | 4 | Artifact count = 1 |
| 32 | 8 | Index offset = 96 + manifest length |
| 40 | 8 | Payload offset = index offset + 64 |
| 48 | 16 | Reserved flags/compression/signature fields, all zero |
| 64 | 32 | SHA256 over the entire file with these 32 bytes zeroed |
| 96 | variable | Canonical manifest |
| index offset | 64 | Single artifact record |
| payload offset | variable | Complete uncompressed legacy MIR 1.0 artifact |

Hash input is streamed over slices without allocating another full-file buffer.
SHA256 output is the standard 32 bytes (big-endian digest words, not an integer
field). A global checksum protects header, manifest, index and payload against
accidental corruption. It is **not authenticity**: an attacker can recompute it.
No signature verification or trust-root configuration is claimed. Nonzero
signature fields are rejected, not treated as successfully verified signatures.

## Manifest

Four strings in this exact order, each encoded as a u32 byte length followed by
strict UTF-8, without NUL termination/padding. Individual lengths <=128 bytes;
no trailing manifest data is accepted.

1. Package name: 1..128 ASCII letters/digits/underscore/hyphen. This is a label,
   not an extraction path. The CLI uses the input's file stem or `app` for stdin.
2. Entry: exact `mozhi/entry.mzx`.
3. Profile: exact `mozhi-native-scalar`.
4. Minimum runtime: exact `3.12.0` for this phase.

No serialized source paths, timestamps, environment variables or secrets are
included. The fixed entry prevents path traversal; nothing is extracted anyway.
A generalized module/dependency/license/capability manifest needs a subsequent
specified format version, not ignored extra fields in this format.

## Artifact record

Offsets below are relative to the start of the record.

| Offset | Bytes | Meaning |
| ---: | ---: | --- |
| 0 | 4 | Kind 1 = scalar MIR 1.0 |
| 4 | 4 | Target 0 = architecture-independent scalar MIR |
| 8 | 8 | Absolute payload offset, equal to header field at 40 |
| 16 | 8 | Exact payload length = total size minus payload offset |
| 24 | 32 | SHA256 of the payload bytes |
| 56 | 8 | Reserved zero |

Exactly one artifact and one canonical contiguous range are accepted. This
eliminates duplicate names/targets, range overlap, holes, ambiguous selection,
external references and extension precedence. Nested packages are rejected:
the inner payload passes the strict legacy decoder, CRC and MIR verifier.
Hashes do not replace semantic verification or authorize execution.

## Meaning of portable in phase 1

Only the **MIR data representation** is architecture independent. A compatible
3.12 native runtime must still exist on the host. Execution currently uses the
existing Linux x86_64/AArch64 JIT, not a new VM or WASM runtime. This is not a
claim of Windows/macOS/WASI support. No native artifact index or native-to-WASM
fallback has been implemented. Requesting native/both package modes or --target
fails before producing an artifact.

## Validation order

1. Bound file size before parsing/allocation driven by untrusted metadata.
2. Check magic/version/header/runtime ABI/exact size and reserved fields.
3. Verify whole-package SHA256.
4. Bound manifest length and require exactly one artifact.
5. Verify canonical offsets and bounds, then parse bounded UTF-8 manifest.
6. Verify exact entry/profile/minimum runtime and safe package label.
7. Validate artifact kind/target/ranges/reserved fields and artifact SHA256.
8. Decode the inner MIR 1.0, validate CRC, counts/types/CFG/initialization.
9. Only an explicit run path constructs the existing native Engine.

Inspect and verify never initialize modules or execute the packaged program.
All package failures use `PKG001`; existing CLI/SRC/MIR/MZX/runtime diagnostics
remain intact. JSON uses the existing `--json` error envelope. Exit status is
0 on success, 1 on failure. No signature/sandbox guarantee is implied.

## Future extension rules

Do not repurpose 2.0 reserved bits, permit unchecked extra records or loosen
2.0 validators without versioning. A future revision must define capability
requirements, extensible canonical manifests, indexes, compression expansion
quotas, target ABI/libc matching and signature coverage together. Old runtimes
must reject required unknown features explicitly. Keep legacy MIR 1.0 readable.
