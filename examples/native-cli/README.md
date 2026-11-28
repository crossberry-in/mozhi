# Native CLI + importable source

Build/install `mozhi-fast` and a C compiler first (see `docs/BUILD.md`).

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
