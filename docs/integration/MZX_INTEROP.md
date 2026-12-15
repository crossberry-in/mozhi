# MZX Interoperability

Status: **implemented and tested** (MZX package 2.0, artifact MIR 1.0,
runtime ABI 1).

## 1. What a MZX package is

`mz build --format mzx --mode portable` produces a single self-contained
binary file containing: a package envelope (name, profile, minimum runtime),
a scalar MIR 1.0 artifact, and a SHA256 integrity seal. There is no foreign
code in the package — only verified Mozhi artifacts.

`mz inspect` prints the declaration:

```text
MZX package 2.0; name hello; profile mozhi-native-scalar; minimum runtime 3.12.0; artifact MIR 1.0; integrity SHA256; unsigned
```

and `mz verify` validates structure + seal:

```text
verified: MZX 1.0 runtime ABI 1
```

## 2. Lifecycle commands

```sh
mz build app.mz --format mzx --mode portable -o app.mzx
mz inspect app.mzx          # format/profile/ABI declaration, no execution
mz verify app.mzx           # integrity + ABI verification, no execution
mz run app.mzx              # execute via CLI
```

Inspect and verify never initialize modules or execute code — they are safe
for supply-chain checks. (Format details: `docs/UNIVERSAL_312_FORMAT.md`.)

## 3. Embedding MZX in external applications

Every binding accepts package BYTES, so hosts can fetch, verify and execute:

| Host | Load call | Verify path |
|---|---|---|
| C / C++ | `mz_runtime_new(bytes, len, …)` | full decode incl. SHA256 + ABI check at load |
| Python | `Runtime.load_bytes(data)` | same, via the same C ABI |
| Rust | `Runtime::load_bytes(vec)` | same |
| Node.js | `Runtime.loadBytes(buffer)` | same |

Recommended distribution flow (tested as Example F):

```sh
mz build portable.mz --format mzx --mode portable -o portable.mzx
sha256sum portable.mzx | sed 's| .*/| |' > portable.sha256   # record seal
mz verify portable.mzx                                        # verify before shipping
./c-package-runner portable.mzx                               # external host executes
```

Expected host output:

```text
engine ABI: 1
package loaded
program output (4 bytes):
385
runtime released
```

## 4. Integrity and compatibility rules

- The engine checks the header magic, format version (1.0 artifact), and
  runtime ABI (1) before anything runs; a mismatch fails with
  `MZX001: unsupported header/version/ABI/features`.
- The SHA256 seal covers the package payload; one flipped byte fails with
  `PKG001: package SHA256 mismatch` (tested — flip a byte and load).
- `minimum runtime 3.12.0` in the envelope is the CLI's declaration;
  hosts should compare `mz_runtime_abi_version()` against the `mz inspect`
  ABI line before trusting a package (done by the C example).
- Size limit: 1 GiB (`MAX_FILE`, 3.16.1; was 16 MiB), enforced in the decoder and bindings.

## 5. Runtime version compatibility

A package declares its minimum runtime; the engine accepts artifacts of the
matching format/ABI. Building packages with a different CLI version than the
embedded engine is unsupported unless the ABI line matches — this is why
hosts print `engine ABI: 1` and compare it in examples.

## 6. Distribution notes

- Packages are portable binaries: the same `portable.mzx` ran through the
  CLI (`mz run`) and through the C host with identical output.
- Signatures are `unsigned` in 3.12.0; the SHA256 seal protects against
  corruption, not against a malicious rebuild — distribute checksums over a
  separate channel.
- **Planned**: dependency manifests, licensing metadata and capability
  declarations in the package envelope (per `docs/UNIVERSAL_312_FORMAT.md`).

## 7. Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| `SRC002: explicit Number return required…` | scalar profile function without return | add `return <number>` or use top-level statements |
| `MZX001: invalid file size` | truncated download | re-fetch, compare `portable.sha256` |
| `PKG001: package SHA256 mismatch` | tampered/corrupted bytes | reject the file |
| `MZX001: unsupported header/version/ABI/features` | engine/package built from different eras | rebuild both from one revision |
