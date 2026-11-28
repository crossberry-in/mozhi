# Native CLI + importable source

Install Mozhi 3.10.0+ and a host C compiler (`cc`, or an executable path
in `CC`). The Linux npm CLI already contains the internal compiler; no
separate Mozhi command or Rust installation is needed.
See the [build guide](../../docs/BUILD.md) for platform support and limits.

From the repository root:

```sh
npm install -g @crossberryweb/mozhi@latest
cd examples/native-cli
```

```sh
mz build                         # actual machine code: dist/release/native-demo
./dist/release/native-demo
mz run                           # builds and runs the configured native project
mz pkg build . --native           # ZIP includes both executable and library source
mz pkg publish . --native         # existing GitHub release flow; requires setup/auth
```

After `mz install ./native-demo.mz.pkg.zip`, import the source module with
`import demo from "native-demo"` and call `demo.fibonacci(20)`.
The executable is platform-specific; it is not itself an importable module.
There is no fixed runtime guarantee.
