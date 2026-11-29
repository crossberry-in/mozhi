# Mozhi 3.11.0 — Troubleshooting

Status: experimental native profile; unsupported features are explicitly labeled.

Unknown help topic: run mz help for fixed topic names; paths are not accepted.
Unsupported syntax/types: read mz help language; do not assume full 3.10 parity.
JIT executable memory prohibited: run in an environment permitting JIT, or wait
for AOT support; there is deliberately no silent execution fallback.
Missing/wrong ELF binary or libc: reinstall the matching validated target; do not
copy an executable across architectures. A dynamic loader error occurs before
CLI startup and may require the OS libc/loader named in package metadata.
An npm missing-bin link cannot be diagnosed by a binary that has been deleted;
inspect/reinstall the package. No install-time JS downloader repairs it.

## `./h.mzx: Permission denied`

`mz build h.mz` writes a MIR artifact for the Mozhi runtime, not a Linux ELF
executable. Run `mz run h.mzx`. `chmod +x h.mzx` does not change its format.
For direct execution use `mz build h.mz --standalone -o h`, then `./h`.
If a real standalone executable cannot run, check filesystem `noexec` policy,
architecture and system loader/libraries; that is a different problem.

## Code works in 3.10 but fails in 3.11 native

Check `mz --version` and `mz help language`. Use `let x = 1`, `x = 2` or
`const limit = 3`, not a `set` keyword. Native functions use Number parameters
and explicit Number returns: `fn add(a, b) { return a + b }`.
`echo`/`print` take one argument; use separate calls for text and numbers.
String concatenation/default arguments, imports and web/package APIs are not
implemented in the scalar profile. See `mz help functions` and `mz help variables`.

## Markdown changed but `mz help` still shows the old text

Offline help is embedded at compile time. Rebuild and reinstall Mozhi to include
updated Markdown; editing a local file cannot override help inside an already
installed executable. These docs changes alone do not update a published binary.
