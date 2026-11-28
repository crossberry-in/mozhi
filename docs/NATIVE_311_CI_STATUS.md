# Native 3.11.0 — push, Actions and /bin installation

> Standalone stripping update: see [the new fix report](NATIVE_311_STANDALONE_REPORT.md).
> Commit `fab6ce8` passed native x86_64/ARM64 CI run `46165782466`;
> earlier evidence below predates that fix.

2026-11-27. User explicitly requested push, Actions build, npm publish and a /bin
installation for testing. This authorizes the current branch push and test setup,
not a bypass of the earlier mandatory release/test gates.

## Local installation executed

- Installed the tested native 3.11.0 release executable into **sandbox** `/bin/mz`
  (`/bin` resolves to `/usr/bin` here) and `/bin/mozhi -> mz`.
- Used a complete temporary executable and an atomic no-overwrite hard link;
  no existing mz/mozhi was overwritten. Verified installed/source SHA256 equality.
- Outside the repository with PATH empty: both aliases' version, `help for`,
  project build, source run and MZX run all PASS; program output was `10`.
- `MOZHI_311_BIN=/bin/mz python3 -B tests/native311_docs_test.py`: 2 tests PASS,
  including all 30 offline topics and the 48 source/MZX/O0/O1 example executions.
- This installation is from the tested local Rust binary, NOT from a registry
  publication. It does not install anything on the user's own computer.

## Actions changes and evidence

The previous pushed checkpoint e3ba950 already had a completed run:
https://github.com/crossberry-in/mozhi/actions/runs/46127490739
GitHub's job API reports:
- rebuilt-std address sanitizer: success;
- rebuilt-std thread sanitizer: success;
- x64: failed in clean compatibility-reference build;
- ARM64: failed in native build/unit stage (exit 101, root cause not yet retrieved).
These are facts about that older commit, not certification of current source or
proof that every local TSan report is false. Local uninstrumented-std TSan remains
recorded as failed. Downloading old full log archives is blocked by this sandbox's
outbound-host policy; check annotations are accessible through api.github.com.

Reproduced the x64 clean-build failure locally: native mode used an `override`
CPPFLAGS assignment, causing GNU make to silently ignore the later ordinary
include-path append. Fixed the include append to use `override` as well.
A clean separate compatibility binary then built and ran (3.10.0); local-only
SQLite header/library flags were supplied because this sandbox lacks dev symlinks.
Actions already installs libsqlite3-dev; no such override is needed there.

The workflow now retains native npm/deb build artifacts and diagnostics separately
for actual x64/ARM64 runners. Pinned upload-artifact v4 commit:
`ea165f8d65b6e75b540449e92b4886f43607fa02`. CI command wrapper streams logs, retains
them and emits failure tails as accessible annotations while preserving failures.
Wrapper success and intentional exit-7 tests both behaved correctly locally.
No registry/GitHub release publication step or secrets were added.

Current-source Actions run will be dispatched after the authorized push; result
must be reported from GitHub, not inferred from configuration.

## npm status

**Not published.** Candidates remain private:true. Full-language/native stdlib
compatibility, current-source sanitizer/platform validation, complete SBOM/security/
provenance and other release requirements are still incomplete. The old 3.10 npm
publisher must not be invoked: it would package the legacy implementation rather
than this Rust candidate. Native staging is for actual-target 3.11.0 tarballs only.
No alternate version, credential printing or immutable-version workaround.

## First current-source run and ARM test correction

Pushed implementation commit `06a76b3`, then explicitly dispatched:
https://github.com/crossberry-in/mozhi/actions/runs/46128669663
- Native x64 job: PASS, including actual npm/deb staging and artifact upload.
- Rebuilt-std address and thread sanitizer jobs: PASS, unsuppressed.
- ARM64: FAILED at compile time in the null-input C ABI unit test, not yet native
  execution. That test hard-coded `[i8;128]` although C `char` is unsigned on Linux
  ARM64. Corrected the test buffer to `[c_char;128]`, matching the unchanged ABI.

These CI sanitizer passes are stronger evidence than the local uninstrumented-std
runs, but do not instrument generated native instructions or prove all races absent.
The corrected ARM test must now pass the actual native runner before platform
validation is claimed. No publication was attempted.

## Verified green native run

After pushing the C-char test correction as `27a7346`, dispatched:
https://github.com/crossberry-in/mozhi/actions/runs/46128807463
GitHub reports **completed / success** for all four jobs:
- actual Linux x64 native build, unit/integration/docs/npm install tests, trace,
  benchmark/mutations, native npm/deb artifact build: PASS;
- actual Linux ARM64 equivalent job, including execution of emitted ARM code,
  shared ABI, standalone, installed tarballs and RW→RX tracing: PASS;
- rebuilt-standard-library address sanitizer: PASS;
- rebuilt-standard-library thread sanitizer: PASS (no suppressions).

The passing source commit is `27a7346e9c40e54b39d8ce4000925e873dee67eb`.
This establishes actual ARM64 runtime validation for the implemented scalar
profile, not just cross compilation. It supersedes the earlier "ARM unexecuted"
checkpoint in the historical implementation/manual text. Both platform npm/deb
artifacts and sanitizer diagnostic logs are attached to the successful run
(retention 14 days). API evidence is retained under
`benchmarks/results/native-311-exact/actions*-46128807463.json`.

Local uninstrumented-std TSan warnings remain historical failed results; the clean
rebuilt-std CI run must not be misreported as a suppression or proof of every
possible race. Hand-emitted instructions still lack sanitizer instrumentation.

All jobs in this **native conformance workflow** are green, not every master-spec
release gate. npm publication remains blocked by missing full-language/stdlib
compatibility and complete security/SBOM/provenance/RC requirements. No registry
publish or GitHub release was performed, and private:true was not removed.
The /bin sandbox installation is still the tested local native 3.11.0 executable;
no installation on the user's own machine or registry install is claimed.
