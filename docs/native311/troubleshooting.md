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
