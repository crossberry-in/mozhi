# math-tools

Clamping, interpolation and array statistics for Mozhi 3.9.0+.

```sh
# Once published (replace OWNER with the publishing account):
nxc install OWNER/math-tools@0.1.0
```

```mozhi
import tool from "math-tools"
```

Exports: `clamp()`, `lerp()`, `sum()`, `mean()`.

See `examples/demo.mz` for a runnable example and `tests/math.test.mz`
for expected behavior. Run `mz --no-ai test` in this directory.
Keep both TOML manifests identical. This is an interpreted source package,
not a native binary module. See ../README.md for deployment instructions.
