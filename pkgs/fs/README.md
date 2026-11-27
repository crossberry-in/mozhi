# fs-tools

Sandbox-aware filesystem convenience helpers for Mozhi 3.9.0+.

```sh
# Once published (replace OWNER with the publishing account):
nxc install OWNER/fs-tools@0.1.0
```

```mozhi
import tool from "fs-tools"
```

Exports: `read_text()`, `write_text()`, `append_line()`, `exists()`, `ensure_dir()`, `remove_file()`, `read_or()`.

See `examples/demo.mz` for a runnable example and `tests/fs.test.mz`
for expected behavior. Run `mz --no-ai test` in this directory.
Keep both TOML manifests identical. This is an interpreted source package,
not a native binary module. See ../README.md for deployment instructions.
