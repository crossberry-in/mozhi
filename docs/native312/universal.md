# Mozhi 3.12.0 — Universal Build System, phase 1

Implemented: versioned MZX package core, verified scalar MIR packaging, legacy
MIR compatibility and existing Linux host standalone reuse. Not implemented:
foreign imports/FFI, WASM, Python embedding, new platform backends, dependency
resolver, signatures, compression, multi-artifact selection or incremental cache.

## Working workflow

Save a supported scalar program as `app.mz`:

```mozhi
fn add(a, b) { return a + b }
echo("Hello from 3.12")
echo(add(20, 22))
```

Expected output:
```text
Hello from 3.12
42
```

```sh
mz --version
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
```

`--format mzx` produces a custom package 2.0 envelope with a bounded manifest,
one architecture-independent MIR artifact and SHA256 integrity. Portable here
means **MIR data**, not WASM or execution on every OS. It still requires a matching
3.12 Linux native runtime. Metadata describes the scalar profile and minimum
runtime explicitly. Checksums are not signatures or permission to trust code.

`--format bin` produces the existing **host Linux** standalone ELF, not AOT.
It needs the normal OS loader/system libraries and JIT permission, not source,
installed Mozhi, Node or a development compiler. It is target specific. Inspect
and verify check the marked ELF/embedded MIR without executing it; they do not
certify all native code or dynamic dependencies.

## Compatibility and limits

Default `mz build app.mz` still produces legacy MIR 1.0. Both old MIR and new
packages work with `mz run app.mzx` or `mz app.mzx`. An old 3.11 reader rejects
package major 2 clearly; it is not upgraded by changing an extension. The scalar
runtime ABI remains 1. Package/source/standalone formats are different contracts.

Stdin remains supported: `mz -`, `mz run -`, `mz check -`, and
`mz build - --format mzx -o app.mzx < app.mz`. Source has the existing 1 MiB bound,
package total size is at most 16 MiB. Existing compiler, output, depth, fuel and
W^X protections remain. Input is not written to a temporary source file.
`--json` comes before the command. Failures exit 1; success exits 0.

Package labels derive from source file stems and accept 1..128 ASCII letters,
digits, hyphen or underscore; stdin uses `app`. Entry is fixed to
`mozhi/entry.mzx`; there is no extraction, external file resolution or arbitrary
native code loading. Corrupt packages fail before the Engine is constructed.

No-input build uses `mz.toml`, legacy `mozhi.toml`, or `main.mz`. Having both
manifest names is an error. Only the existing scalar config subset works:

```toml
[project]
name = "app"
entry = "app.mz"

[build]
mode = "mzx"
opt_level = 0
```

Select package format on the CLI; the full master-spec config (`[targets]`,
`[foreign]`, `[languages]`, etc.) is not yet accepted. Explicit file input bypasses
project config. Default output naming stays `app.mzx` / `app.native`; use `-o`
for `build/app` paths. No placeholders are generated for unsupported outputs.
`--format all`, package `--mode native|both`, any `--target`, and foreign imports
fail explicitly. Do not combine legacy --standalone with --format.

Earlier 3.11 help topics describe inherited scalar features; this topic describes
the 3.12 package additions. No full-language compatibility is implied. The
installer still supports 3.11 only; no 3.12 package has been published.

Engineering design: `docs/UNIVERSAL_312_DESIGN.md`.
Exact format: `docs/UNIVERSAL_312_FORMAT.md`.
Execution/test evidence: `docs/UNIVERSAL_312_REPORT.md`.
