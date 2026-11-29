# mznn package import compatibility — Mozhi 3.11.0 native

## Result

**Not compatible with the current native scalar runtime. Import/test execution
failed; no neural-network training or successful package import is claimed.**

Inspected repository: <https://github.com/crossberry-in/mznn>, commit
`379f814b3a040cc4b298f6fe45aa47a091968368`.
Package: `pkg/mznn/package.toml`, name `mznn`, version **3.0.0**,
module source `pkg/mznn/src/mod.mz`. This package version is independent of
Mozhi **3.11.0**, which was not changed.

## Actual test setup

Cloned the dependency into ignored `interpreter/build/mznn-import-test/repo`.
Inspected its manifest, module source, package tests and examples. Copied the
package into a temporary project's `nx_modules/mznn` to test the documented
local package layout. Ran the locally built native `target/release/mz` on Linux
x86_64 with empty `PATH`. No package build hooks or dependency shell scripts
were executed. No global installation, registry publication or modifications
to the upstream repository were performed. No Python/JavaScript/C++/legacy
interpreter was used as an execution fallback.

Minimal attempted source:

```text
import mod from "mznn"
echo(mod.version())
```

This is an attempted compatibility test, **not working native 3.11 syntax**.

## Exact results

All cases below exited **1** with no program stdout:

| Case | Native command | Diagnostic |
| --- | --- | --- |
| Import only | `mz check import-only.mz` | `SRC001 at byte 0: unsupported construct in experimental native frontend` |
| Import and version | `mz run smoke.mz` | `SRC001 at byte 31: unsupported character/token` |
| Upstream package tests | `mz run nx_modules/mznn/tests/test_basic.mz` | `SRC001 at byte 100: unsupported character/token` |
| Upstream training demo | `mz check nx_modules/mznn/examples/demo.mz` | `SRC001 at byte 77: unsupported character/token` |
| Module source | `mz check nx_modules/mznn/src/mod.mz` | `SRC001 at byte 2990: unsupported character/token` |
| Upstream scalar/array forward demo | `mz check examples/xor_forward_demo.mz` | `SRC001 at byte 966: unsupported character/token` |

The lexer processes the whole source before parsing; property/index syntax or
return annotations can therefore report a character/token error before the
parser reaches an earlier import statement. The import-only test isolates the
missing import support. These are real failed compatibility probes, not six
passing mznn tests. Package source itself is also rejected, so changing its
installation path cannot resolve the language incompatibilities.

## Required capabilities not implemented in native 3.11 yet

Inspection of the actual package source shows dependencies on:

- Package imports and property-qualified function calls.
- Function return annotations, including `-> float`, `-> string`, `-> Layer` and
  `-> Model`; current native functions have Number-only parameters/results.
- Arrays, nested arrays, indexing and mutation; `len` and `push`.
- Struct declarations/construction and mutable field/property access.
- Dynamic strings, concatenation, string comparisons and conversion functions.
- Math functions such as `pow`, `sqrt` and `log`; the simplified forward example
  also uses exponentiation `**`.
- JSON/data parsing and file APIs for save/load.

The current native speed improvement does not add these capabilities. The full
module cannot safely be made usable by stripping annotations, pasting source
into a script or silently delegating to a different runtime. See
[NATIVE_311_SCRIPTING_REPORT.md](NATIVE_311_SCRIPTING_REPORT.md) for the pending
dynamic-language/module/library phases.

The package README's `mod.demo()` example also does not match the inspected
module, which defines `version`, `info`, model/training functions but no `demo`
function. The probe deliberately used `mod.version()` instead; it still cannot
pass native parsing.

## Preserved state and remaining work

Only this compatibility report was added for the test task. Existing source/docs
changes were preserved. No commit, push, PR or release action was performed.
Disposable clone and raw result JSON remain in the ignored test build directory.
No ARM64 execution or neural-network performance measurement was attempted.

To make this package run natively, implement and test the missing language/module
foundation and math/data APIs first, then rerun the unmodified upstream package
suite, forward computation and training examples. Import success alone will not
prove numerical correctness or training behavior. This report does not assert
that the package works with another Mozhi runtime; that was not tested here.
