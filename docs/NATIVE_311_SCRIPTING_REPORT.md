# Mozhi 3.11.0 scripting — phase 1 implementation report

## Outcome and scope

**Phase 1 implemented and tested: bounded native source execution from stdin.**
This is not completion of the full scripting/standard-library request. Version
remains exactly **3.11.0**. No version scheme, runtime ABI, MZX format, JIT
architecture or language evaluation semantics were changed.

The requested HTTP/JSON/Base64/filesystem/shell download-and-automation script
**does not work yet and is not claimed to work**. No parser-only imports, arrays,
objects, exceptions or host-library calls were added. Existing scalar functions,
variables, branches and loops work from stdin through the existing native pipeline.

No commit, push, pull-request creation, workflow dispatch or package publication
was performed for this task. Pre-existing uncommitted implementation/docs work
was preserved. New behavior is available in a newly built native binary, not in
an already installed/published immutable runtime.

## Architecture inspected before implementation

- `compiler/frontend/src/lib.rs`: bounded UTF-8 lexer/parser and scalar lowering;
  named numeric functions, not a dynamic object/module evaluator.
- `compiler/mir/src/lib.rs`: Number/Bool/String slot types, literal string handles,
  explicit instructions and Number-only function parameter/return verification.
- `compiler/mzx/src/lib.rs`: bounded MZX 1.0 encoding/decoding and runtime ABI 1.
  There are no host-call, array/object, null or exception encodings.
- `compiler/backend/native/src/lib.rs`: x86_64/AArch64 native emitters with checked
  runtime helper imports, numeric call conventions and fuel checks.
- `runtime/engine/src/lib.rs`, `ffi.rs`, `memory.rs`: tagged scalar values,
  module-owned strings, per-run limits, lazy JIT and RW-to-RX code publication.

Introducing all requested dynamic APIs directly into this representation without
coordinating verification, serialization, both backends and resource ownership
would be unsafe. The request explicitly permits working implementation phases;
this phase establishes actual terminal source execution without such a migration.

## Implemented changes

- New `compiler/main/src/stdin_source.rs`: bounded `Read` adapter, strict UTF-8,
  no temporary source, source compilation and source-origin diagnostics.
- `compiler/frontend/src/lib.rs`: exposes the existing `MAX_SOURCE` constant so
  the stdin reader and frontend share the same 1 MiB source limit.
- `compiler/main/src/main.rs`: `mz -` normalizes to the normal `run -` path;
  explicit `-` bypasses project lookup. Existing limits, optimizer and engine are
  reused. `check -` and explicit-output `build -` are also supported.
- `compiler/main/src/standalone.rs`: newer LLVM marks the launch section with
  `SHF_GNU_RETAIN`. Accept that linker-GC-only flag in addition to read-only ALLOC.
  Writable/executable/non-ALLOC/unknown flags still fail. A new unit test checks
  both accepted values and seven rejected flag combinations. This resolves the
  previously observed local newer-toolchain standalone failure, without changing
  payload layout, memory permissions, MZX or ABI. Stripping regressions pass.
- `compiler/main/src/help.rs`: embeds actual stdin usage and honest shell status.
- `tests/native311_stdin_test.py`: 21 end-to-end stdin tests.
- `benchmarks/native311_stdin.py`: verified startup-inclusive smoke measurements.
- `.github/workflows/native-311.yml` and `mz-installer.yml`: add the stdin test
  runner to their existing native x64/ARM jobs. **Not dispatched for this task.**

There are no new language-level standard-library APIs in this phase. Existing
single-argument `echo`/`print` intrinsics remain available. `mz help shell`
explains the unavailable API; it does not enable shell execution.

## Working commands

```sh
mz - <<'MZ'
echo("Hello from Mozhi")
let x = 100
echo(x * 2)
MZ

mz - <<'MOZHI'
echo("Custom delimiter")
MOZHI

cat program.mz | mz -
mz - < program.mz
mz run - < program.mz
mz check - < program.mz
mz build - -o program.mzx < program.mz
mz run program.mzx
mz build - --standalone -o program < program.mz
./program
mz --json - < program.mz
mz - -O1 --fuel 100000 --stats < program.mz
```

The shell, not Mozhi, handles heredoc delimiters. Quoted delimiters prevent host
shell expansion. `-` always means source, never binary MZX auto-detection or a
literal filename. For a literal filename use `./-`. `build -` requires `-o` and
rejects output sentinel `-`; verify/inspect continue to require MZX files.

## Safety, limits and diagnostics

Input is read in memory until EOF, up to 1,048,576 source bytes plus one byte to
detect overflow. The native frontend still applies token, nesting, literal and
MIR limits. No code executes if input is invalid, oversized or fails to read.
Interrupted reads are retried by the standard reader. Empty input succeeds.
Invalid UTF-8/NUL fail; there is no lossy source conversion.

Existing runtime fuel/depth/output/code-memory quotas apply unchanged. Tests
exercise fuel exhaustion, denied output and output overflow through stdin. There
is no wall-clock stdin-read timeout, and fuel is not a timeout or an OS sandbox.
Source reading waits for EOF (or size/read failure); callers control the pipe.

Parser/lexer diagnostics add `<stdin>:line:column` and preserve their existing
codes/byte offsets. Columns count Unicode scalar characters, starting at 1.
Lowering/runtime errors identify `<stdin>` but lack exact locations because
those stages do not carry source spans today. JSON errors retain the CLI's
existing envelope. Successful execution exits 0; input/compile/runtime errors
exit 1. No language-level `shell.exit` or other custom exit API is implemented.

This phase grants no subprocess, file or network API to scripts. `--allow-shell`
is rejected rather than accepted as an inert/misleading flag. The target imports
and command calls fail before side effects. Do not pipe untrusted remote data
into `mz -`: that intentionally executes code, not a safe data parser. Future
host APIs must separately enforce permissions and blocking-operation quotas.

## Executed tests and exact results

Current environment: native **Linux x86_64**. Developer toolchain: Rust/Cargo
1.100.1 from SHA256-verified PyPI toolchain wheels, system `cc`/GNU BFD linker.
These are build/test tools, not installed-language runtime dependencies. The
repository's pinned Rust 1.85 CI was not run for these uncommitted changes.

| Check | Result |
| --- | --- |
| `cargo test --offline --locked --workspace --all-targets` | **44 passed, 0 failed, 1 ignored** (existing optional ARM ELF layout test) |
| New stdin Rust unit coverage | **6 passed**: empty/interrupted input, input-error redaction, bounds, UTF-8, location mapping, no binary stdin auto-detection |
| New standalone marker flag unit coverage | **1 passed**, including accepted/rejected flag cases |
| `tests/native311_stdin_test.py` | **21 passed, 0 skipped** |
| `tests/native311_test.py` with native runtime and C reference | **26 passed, 0 skipped** |
| `tests/native311_docs_test.py` | **2 passed**, including 19 paired manual examples as source/MZX at O0/O1 and exact offline-help bytes |
| `tests/native311_standalone_test.py` | **6 passed**, including direct execution without source, stripping and corrupt-payload refusal |
| `tests/native311_package_test.py` | **6 passed**, local offline npm/deb staging/install checks; no publication |
| Bounded source/MZX mutation smoke | **1,000 cases completed**, seed 311, 9 valid inputs, no crash; not coverage-guided certification |
| Existing native syscall trace | **Passed** for version/help/file/MZX/standalone; no child process, no W+X mapping attempt, expected RW-to-RX JIT transitions |
| Diff whitespace | `git diff --check` passed |

The C reference was built into isolated `interpreter/build/scripting-reference`
with `MOZHI_NATIVE=0`, `MOZHI_NO_DB`, no SQLite requirement. It is only a
regression oracle; native stdin never invokes it. The earlier integration run
skipped 3 C-reference cases before this reference existed; the final run passes
all 26. The initial newer-LLVM standalone failure was resolved by the narrowly
validated marker flag compatibility change above, then all suites reran.

Stdin coverage includes real bash heredocs/custom delimiters, pipe/redirection,
Unicode/CRLF, EOF/empty input, exact/over source size, token quota, read error,
syntax location, JSON errors, no project/dash-file lookup, no cwd writes,
check/build/MZX/standalone round trips, golden MZX identity, invalid options
rejected before waiting for EOF, preserved runtime budgets and unsupported host
APIs failing without side effects. Empty `PATH` tests prove native execution
requires no Python/Node/compiler/shell process; Python/bash are test drivers only.

**ARM64 status for this change:** no hardware execution, cross-compilation or
emulation performed. Existing backend layout tests execute on x64; that is not
ARM execution. Earlier successful ARM64 CI predates this uncommitted phase and
must not be represented as validation of it. Updated CI contains the new tests
for the next authorized run. No sanitizer run is claimed for this phase.

## Performance measurements

`python3 -B benchmarks/native311_stdin.py`, 3 warmups + 15 measured samples per
case; all samples verify exit 0 and exact `42` output. Numbers include process
startup, input, compile, JIT and output on this sandbox, not a speedup claim.

| Case | Source bytes | Median | P95 |
| --- | ---: | ---: | ---: |
| File source | 9 | 1.382 ms | 1.489 ms |
| Stdin source | 9 | 1.347 ms | 1.439 ms |
| Stdin at source limit | 1,048,576 | 4.760 ms | 7.783 ms |

The 1 MiB case is `echo(42)` padded with whitespace to the input limit. It tests
source ingestion, **not large-file processing or JSON throughput**. No shell
process-creation, HTTP, file API or JSON benchmark is claimed: those APIs do not
exist yet. Binary SHA256 for this local sample:
`2d8c9427282e689d7bc5d2ef54778f9f71f4459c0a44a16df726133d37a5a0bb`.
Disposable raw samples/logs are under `interpreter/build/scripting-tools/`;
the benchmark driver can regenerate them. They are not committed binaries.

## Updated documentation

- New `docs/native311/stdin.md`: all working input commands, errors and limits.
- New `docs/native311/shell.md`: explicit unavailable API/permission status.
- `docs/native311/stdlib.md`: actual API matrix, not hypothetical availability.
- `docs/native311/{build,run,cli,getting-started,index}.md`: stdin workflow.
- `README.md`, `docs/CLI.md`, `docs/TESTING.md`, `benchmarks/README.md` and this
  report; earlier uncommitted language/function/variable docs are preserved.
- `mz help stdin`, `mz help shell` and `mz help stdlib` are compiled into rebuilt
  binaries. Published packages are not changed by editing Markdown.

## Remaining working phases (all retain version 3.11.0)

1. **Dynamic data foundation:** bounded owned strings/bytes, arrays, dictionaries,
   null, index/property operations, concatenation/methods, safe type checks,
   iteration, structured returns and exceptions. Implement verifier, optimizer,
   MZX serialization, both native emitters and runtime lifetimes together; retain
   scalar fixtures and evaluation order. Any unavoidable schema/capability
   extension must keep old artifacts readable and fail clearly on old runtimes.
2. **Modules and local data:** native-only module registry with once-only safe
   initialization; JSON/Base64/path/filesystem APIs, quotas, permission/error
   behavior, strict decoding and atomic/safe-overwrite policies. No dynamic code
   evaluation or automatic downloads. Add binary/error/Unicode tests first.
3. **Permitted subprocesses:** `--allow-shell` denied by default, argument arrays,
   explicit command-string shell interpretation, structured results, cwd/env,
   exit handling, redaction, timeouts, simultaneous stdout/stderr draining,
   combined quotas and child/descendant cleanup. Fuel alone is insufficient.
4. **HTTP/HTTPS:** vetted native TLS client, certificate validation, safe redirects,
   methods/headers/body, connect/read deadlines, response-size/header budgets,
   secret redaction and local HTTP/TLS failure fixtures. No remote execution.
5. **Integrated automation:** execute the user's complete equivalent script,
   download/file/JSON/Base64/archive/package workflows, native x64/ARM64 tests,
   sanitizers and operation-specific file/JSON/subprocess performance measurements.
   Only then describe full native scripting as complete.

These are pending implementation phases, not implemented APIs or promised test
results. No release authorization is inferred for any of them.

## Subsequent authorized push and native CI

Source commit `0813a6a5c5ed7ece8c2737edbcb05f79d24de790` was later pushed on the
user's explicit instruction. [Actions run 46242944882](https://github.com/crossberry-in/mozhi/actions/runs/46242944882)
passed native x64 **and native ARM64** builds/tests, including the stdin suite,
on Rust 1.85.0. This supersedes the local-handoff ARM/toolchain validation limits
above. It does not implement subsequent scripting phases or benchmark ARM speed.
Updated installer/runtime candidates were staged, but no new registry payload
was published; see [installer update status](MZ_INSTALLER_REPORT.md).
