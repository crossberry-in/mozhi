# Mozhi 3.11.0 — Standalone executables and stripping

Status: experimental native Linux x64/ARM64 container; still lazy JIT, NOT AOT.
The stripping regression fix must be validated on each native target; an older
passing non-stripping ARM test does not validate this change.

Default `mz build hello.mz` produces `hello.mzx`, an artifact for
`mz run hello.mzx`, **not** `./hello.mzx`. `chmod +x` cannot convert it into
an ELF executable. `--standalone` selects executable output; without `-o` it
uses `hello.native`, which you run as `./hello.native`.

Save the example below as hello.mz, then run:

```sh
mz build hello.mz --standalone -o hello
./hello
rm hello.mz
./hello
strip --strip-all hello
./hello
```

Each execution must exit 0 and print the same two lines. Neither original source,
a separate MZX file, Node, Mozhi installation nor a development compiler is needed
at runtime. The target's normal system dynamic loader/libraries and permission to
use JIT memory are still required. Do not rename binaries across architectures.

Example:
```mozhi
echo("Hello from ARM64!")
echo(6 * 7)
```

Expected output:
```text
Hello from ARM64!
42
```

Startup uses a dedicated standalone entry before CLI argument parsing or project
lookup. Arguments (including --help/--version) do not invoke the Mozhi CLI; the
current scalar profile has no program-argument API and ignores them. Use the normal
mz executable to build/check/run other files or access offline help.

The new ELF section container stores raw MZX 1.0 in .mozhi.mzx and a read-only,
loadable .mozhi.mode launch marker. Default GNU strip, --strip-all, --strip-debug
and --strip-unneeded preserve the payload; repeated stripping is tested. The
builder performs the ELF update itself, not via objcopy/linker/compiler processes.
PIE entry point, load segments, GNU_STACK, RELRO and BIND_NOW are not rewritten.
MZX format 1.0/runtime ABI 1 are unchanged; container layout is independently v2.

A marked executable with missing, truncated, incompatible or corrupt payload
exits 1 with MZX001 diagnostics, never general CLI usage. Removing .mozhi.mzx
explicitly, deleting ELF section metadata (for example with sstrip), or arbitrary
ELF packing/editing is unsupported. LLVM objcopy --strip-all also removes this
non-allocated payload section and is not supported; use GNU strip as shown. The runtime must be able to read its own ELF
through the OS-reported current executable path; unusual proot/filesystem policies
can still prevent that and produce an error. This is not an OS sandbox/signature.

Old standalone executables used an unreferenced EOF trailer. GNU strip can remove
that entire trailer and program; those old files cannot be repaired by the new
loader. Upgrade mz to a build containing this fix and rebuild from source or MZX.
A normal .mzx file remains readable; there is no MZX format migration required.
