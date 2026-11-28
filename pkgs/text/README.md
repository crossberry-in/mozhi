# text-tools

Byte-oriented text and ASCII case helpers for Mozhi 3.9.0+.

```sh
# Once published (replace OWNER with the publishing account):
nxc install OWNER/text-tools@0.1.0
```

```mozhi
import tool from "text-tools"
```

Exports: `repeat_text()`, `starts_with()`, `ends_with()`, `ascii_lower()`.

See `examples/demo.mz` for a runnable example and `tests/text.test.mz`
for expected behavior. Run `mz --no-ai test` in this directory.
Keep both TOML manifests identical. This is an interpreted source package,
not a native binary module. See ../README.md for deployment instructions.
