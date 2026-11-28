# Mozhi 3.11.0 — Native installation and package status

Status: experimental native profile; unsupported features are explicitly labeled.

Release target: @crossberryweb/mozhi@3.11.0. Not published by these docs.
Do not confuse the existing published 3.10 package with this native candidate.
A local platform tarball can be installed with npm install --ignore-scripts
/absolute/path/to/package.tgz; local aliases are node_modules/.bin/mz and mozhi.
npm/Node is required at installation time only. Native binaries have no Node
runtime dependency. Target packages declare Linux, CPU and GNU libc constraints.
Only Linux x64 is locally validated; ARM64 needs native CI validation. macOS,
Windows and musl are unsupported by this native runtime. Never rename binaries.
The stage tool also builds a Node-free .deb; privileged OS installation is untested.
