# Mozhi packages

Mozhi packages published to NxMirror using `nxc`. Each package has synchronized
`package.toml`/`mozhi.toml`, tests, examples and documentation.

## Native tools

[`lexer/`](lexer/README.md) — `mozhi-lexer`: native UTF-8 source tokenization,
JSON/NDJSON/table output, spans, literals and diagnostics. Linux glibc x64 and
ARM64 binaries are built and tested; native implementation source stays in this
repository and is excluded from registry archives. Its small Mozhi module is
metadata-only, not a native module loader. See
[development/release instructions](lexer/DEVELOPMENT.md).

**Published:** `admin/mozhi-lexer@0.1.0` —
[verified binary release](https://github.com/crossberry-in/mozhi/actions/runs/46045027492).

```sh
nxc install admin/mozhi-lexer@0.1.0
# ARM64 Ubuntu/Noxs:
printf 'let value = 42\n' | ./nx_modules/mozhi-lexer/bin/linux-arm64/mozhi-lexer --json
```

## Source libraries

The following source libraries require Mozhi 3.9.0+ but no native compilation.

| Folder | Registry name | Functions |
| --- | --- | --- |
| `fs/` | `fs-tools` | read/write text, append a line, existence, ensure directory, remove file, fallback read |
| `text/` | `text-tools` | repeat, prefix/suffix checks, ASCII lowercase |
| `math/` | `math-tools` | clamp, linear interpolation, sum, mean |

All three versions `0.1.0` were published under **admin** on 2026-11-27.
[Successful deployment and anonymous installation checks](https://github.com/crossberry-in/mozhi/actions/runs/46042463691).
The run's `mozhi-packages` artifact contains ZIPs and `packages-report.json`.
`fs-tools` deliberately avoids the reserved built-in name `fs` (your existing
`admin/fs@0.1.0` is not changed). Do not republish these immutable versions.

## Verify locally

Requires Python 3.11+, npm-installed `mz`, and no credentials:

```sh
python3 scripts/packages.py --output /tmp/mozhi-pkgs-check
# Or just one package:
python3 scripts/packages.py --only fs --output /tmp/mozhi-fs-check
```

Use a fresh output directory. The runner tests all selected packages first,
runs examples and invalid-input assertions, builds ZIPs, installs them locally,
and runs the assertions again through installed package imports. Archives and
`packages-report.json` are saved to the output directory. Source is staged in
temporary directories, so builds never dirty this collection.

## Publish with NXC_TOKEN

Store the token as an Actions secret named `NXC_TOKEN` in the **Mz** environment
(or repository). Never place credentials in source, manifests, or workflow inputs.
The workflow uses `nxc login --method token` with the secret in its environment;
the temporary login/config directory is deleted when the runner exits.

```sh
gh workflow run release.yml --ref arena/5489fe5b-mozhi \
  -f component=pkgs-publish -f packages=all
# Verification only, no registry writes:
gh workflow run release.yml --ref arena/5489fe5b-mozhi \
  -f component=pkgs-check -f packages=all
```

`packages` accepts `all`, `fs`, `text`, or `math`. Publication is explicit, never
triggered by pushing commits. All selected packages must pass local verification
before any is published. Each publication is followed by a fresh anonymous
`nxc install OWNER/NAME@VERSION`, source comparison, and installed-import tests.
The report records partial successes if a later package fails; multi-package
publication is not atomic. Existing versions are immutable: conflicts abort,
without overwriting or automatically changing a version. To release an update,
edit **both** manifests to a new version and rerun tests before publishing.

On a machine with `nxc`, `mz`, Python 3.11+, and `NXC_TOKEN` already securely set:

```sh
python3 scripts/packages.py --publish --output /tmp/mozhi-pkgs-release
```

Install the verified published releases without login:

```sh
nxc install admin/fs-tools@0.1.0
nxc install admin/text-tools@0.1.0
nxc install admin/math-tools@0.1.0
```

```mozhi
import files from "fs-tools"
import text from "text-tools"
import stats from "math-tools"
files.write_text("message.txt", text.ascii_lower("HELLO MOZHI"))
echo(files.read_text("message.txt"))
echo(stats.mean([10, 20, 30]))
files.remove_file("message.txt")
```

## Behavior and limits

- Filesystem helpers preserve the built-in fs sandbox and propagate errors.
  `read_or` only falls back for a missing path; it does not swallow other errors.
  `ensure_dir` uses recursive `fs.mkdir`; `remove_file` never requests recursive
  deletion. Writes are not atomic or implicitly parent-creating.
- Text helpers use byte-oriented matching. `ascii_lower` changes ASCII A–Z only,
  preserving other bytes, including UTF-8 text. Repeat count must be a
  non-negative integer. Large repetition outputs can consume significant memory.
- `clamp` requires `low <= high`. `sum([])` is zero; `mean([])` fails rather than
  dividing by zero. Mean uses floating-point division. Lerp permits extrapolation.
- Built-in operations provide type errors; these helpers do not coerce arbitrary
  input types. See the package tests for supported inputs.
