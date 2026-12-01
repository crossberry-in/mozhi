# Mozhi 3.11.0 — Native installation and package status

Status: experimental native profile; unsupported features are explicitly labeled.

Release target: @crossberryweb/mozhi@3.11.0. Not published by these docs.
Do not confuse the existing published 3.10 package with this native candidate.
A local platform tarball can be installed with npm install --ignore-scripts
/absolute/path/to/package.tgz; local aliases are node_modules/.bin/mz and mozhi.
npm/Node is required at installation time only. Native binaries have no Node
runtime dependency. Target packages declare Linux, CPU and GNU libc constraints.
Native x64 and ARM64 installer/runtime validation passed in Actions run
46174633899. macOS, Windows and musl are unsupported by this native runtime.
Never rename binaries across architectures.
The stage tool also builds a Node-free .deb; privileged OS installation is untested.

## NXC runtime versus installer

`admin/mozhi@3.11.0` runtime publication succeeded in
[Actions run 46174633899](https://github.com/crossberry-in/mozhi/actions/runs/46174633899).
**`admin/mz-installer` is not published**: NXC native executable/PATH packaging
remains unverified. Do not treat `nxc install admin/mz-installer` as ready.
Anonymous end-to-end NXC installation is not verified. The separate
[installer report](../MZ_INSTALLER_REPORT.md) records the exact scope. npm 3.11
publication is not implied by NXC runtime publication.

After obtaining a matching native `mz`, start with `mz --version`,
`mz run h.mz`, `mz build h.mz`, then `mz run h.mzx`. To run `./h`, build with
`mz build h.mz --standalone -o h`. See [getting started](getting-started.md).
