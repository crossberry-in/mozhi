# Mozhi 3.11.0 native installer candidate

## Outcome

Implemented native **mz-installer 0.1.0** for Linux x86_64 and AArch64, with a separately packaged **Mozhi 3.11.0** runtime. Language version, runtime ABI and language behavior are unchanged by this installer work.

**Not published. The requested `nxc install admin/mz-installer` entry point remains unverified and incomplete.** At initial local handoff, no workflow had been dispatched, no release created, and no commit or push made. The subsequent user instruction authorizes push and publication; see the publication follow-up below for its outcome. Pre-existing ARM64/compiler/documentation/results work was preserved. The existing `/bin/mz` was not replaced; installation tests use temporary destinations.

## Files added

- `installer/go.mod`, `main.go`, `registry.go`, `payload.go`, `store.go`: standard-library Go CLI, registry validation, safe archive extraction, receipts and transactional installation.
- `installer/installer_test.go`: TLS fixtures, malicious input/ownership tests, recovery tests and real runtime execution.
- `installer/README.md`: usage, security model, destinations and limitations.
- `scripts/mz_installer_package.py`: deterministic bounded runtime and installer transport staging; no publication.
- `scripts/mz_nxc_publish.py`: separately gated runtime-only publisher using the documented registry API.
- `tests/mz_installer_package_test.py`: packaging and mocked publication gates.
- `.github/workflows/mz-installer.yml`: manually triggered native x64/ARM test/build/staging jobs, optional runtime-only publication through environment `Mz` and its existing `NXC_TOKEN`.
- This report.

## Architecture and commands

The installer is a statically linked Go executable built with `CGO_ENABLED=0`. End users need no Go, Node, Python, JavaScript, source checkout or downloaded shell script. System HTTPS CA roots are required. The Mozhi payload remains a Linux native executable with its normal Linux loader/glibc and JIT requirements.

Developer commands (Go 1.24+ and a separately built Mozhi runtime):

```sh
(cd installer && CGO_ENABLED=0 go build -trimpath -ldflags='-s -w -buildid=' -o mz-installer .)
(cd installer && go vet ./... && go test -race ./...)
MOZHI_INSTALLER_TEST_MZ="$PWD/target/release/mz" sh -c 'cd installer && go test -v ./...'
python3 -B tests/mz_installer_package_test.py
```

Cross-build with `GOOS=linux GOARCH=arm64 CGO_ENABLED=0`; this is not ARM hardware execution. The compiled CLI exposes:

```text
mz-installer install [3.11.0] [--user | --prefix /absolute/path]
mz-installer update [--user | --prefix /absolute/path]
mz-installer doctor [--user | --prefix /absolute/path]
mz-installer uninstall [--user | --prefix /absolute/path]
mz-installer version
```

Default install prefers the canonical `/bin/mz` location with `/opt/mozhi` when safely writable and not occupied by unrelated content; otherwise it chooses home-local storage and reports PATH guidance. No sudo, shell profile editing or unrelated binary overwrite occurs. A custom prefix is useful for isolated testing. Public runtime resolution/download requires the official service to be reachable and the expected payload to be published; building the CLI alone does not make this a working public installation.

Only stable compatible version **3.11.0** is currently allowlisted. `update` can safely reinstall that supported release, not silently upgrade the language. Registry identity, HTTPS origin, size and SHA256 are validated before archive parsing or execution. A Mozhi-owned manifest validates individual files and ELF architecture. This is trusted-registry integrity, not independently signed release authenticity.

Fresh generation staging, version/program execution checks, receipts, exclusive flock, atomic current links and a synced transaction journal support rollback/recovery. Uninstall validates owned content before removal and retains `.owner`/`.lock`. Modified files and unowned stores fail closed. No claim of exhaustive power-loss or hostile-same-UID safety is made; a crash-abandoned incomplete generation can require manual inspection.

## Executed validation

| Check | Result and scope |
| --- | --- |
| Go tests against final staged universal runtime archive | **17 top-level tests + 17 subtests passed, zero skipped** |
| Race detector and `go vet` | Passed after the final installer code changes |
| Actual x86_64 installation | Temporary prefix: installed real Mozhi, checked version, resolved it through PATH, executed an actual `.mz` program, checked doctor and uninstalled |
| Destination selection | Default/user/explicit-prefix selection tested; actual system `/bin` mutation deliberately not performed |
| ARM64 | Installer and runtime cross-built; ELF architecture checked; synthetic ARM payload selection and verification mocks tested. **No ARM hardware execution** |
| Security/failure fixtures | HTTPS origin/redirects, malformed/duplicate/nested metadata, checksum mismatch, truncated download, unsafe archives, ownership/link safety, reinstall, failed activation rollback, journal recovery, lock exclusion, uninstall refusal for modified content |
| Activated permissions | Store/release/bin directories traversable; nonsecret ownership marker and receipt readable for ordinary-user doctor |
| Python packaging/publisher | **6 passed**; deterministic archives, architecture/size gates, token/admin gates, immutable 409 stop, staging integrity, exact publication response and anonymous metadata checks. Publication is mocked, not live |
| Rust workspace regression | **37 passed**, with the pre-existing ignored test remaining ignored |
| Native integration/docs/standalone/package regressions | **26 / 2 / 6 / 6 passed** |
| Actions workflow | Authored but **not dispatched or runner-validated**; no CI success is claimed |

Go runtime tests use a local TLS registry fixture and the exact compressed staged runtime, not the live NXC service. Optional runtime tests require `MOZHI_INSTALLER_TEST_MZ` or `MOZHI_INSTALLER_TEST_ARCHIVE`; a plain developer `go test` without those inputs does not prove actual Mozhi execution. Cross-builds and mocks do not establish ARM hardware correctness or performance. Prior ARM device verification remains pending separately.

## Final local staging evidence

These identities supersede earlier intermediate staging outputs. Files were generated under ignored `interpreter/build/mz-installer-staged-final/`; binaries/logs in build directories are disposable and may not persist with repository snapshots. This report preserves identities, not a public download promise. Rebuilds with different toolchains or inputs need new checksums.

| Artifact | Compressed bytes | SHA256 |
| --- | ---: | --- |
| `mozhi-3.11.0.tar.gz` | 687706 | `a273078e40d4ad28c02cbfeb84a490335234ba38d7b0d07b0a53044fed848e7a` |
| `mz-installer-0.1.0-linux-x86_64.tar.gz` | 2669050 | `e67d9a1503e27ae6dbc63f2c8fa1e8db1273ee88d523fdfbdaa91ed3a0dc2775` |
| `mz-installer-0.1.0-linux-aarch64.tar.gz` | 2433141 | `e5136885ad172eb30678cd4bdd9012322bf2c7f6f15b100309d387844a5c0676` |

The runtime includes both target binaries and common docs/licenses with a Mozhi schema-1 manifest. The installer tarballs are **transport candidates only, not verified NXC packages**. Each fits the documented 4 MiB artifact cap separately; together the installer transports exceed it. Do not invent universal-package or architecture-selection fields to bypass this blocker.

## API evidence and publication blockers

Research used official `crossberry-in/NxMirror-Android` source at main commit `3e731379e25986e2e7200b8873486e54e46a0802b`, specifically `src/services/api/registry.ts`, `src/types/api.ts` and `docs/API-INTEGRATION.md`:

- `GET /api/registry/package/:owner/:name`: package identity and public version metadata including version, size, SHA256, filename and download URL.
- `GET /api/registry/download/:owner/:name[/:version]`: gzip bytes or redirect to a site file proxy.
- `GET /api/auth/me`: authenticated account identity.
- `POST /api/cloud/publish`: bearer-authenticated JSON artifact publication, 4 MiB limit, immutable conflict 409 and success metadata.

Source: <https://github.com/crossberry-in/NxMirror-Android/tree/3e731379e25986e2e7200b8873486e54e46a0802b>.

This proves a documented opaque artifact API, **not the native NXC client's binary-selection/PATH package format**. The sandbox had no `nxc` executable; NxMirror live TLS access failed, Demoapi source access returned 403, and `gh secret list --env Mz` returned 403. No secret values were retrieved or logged. The workflow references the existing secret without embedding it in binaries or passing it to end users.

The publisher intentionally handles only `admin/mozhi`, refuses wrong ownership/tampered staging/immutable conflicts, and checks exact server and anonymous metadata responses. It does not publish `admin/mz-installer`, overwrite releases or imply anonymous installation success. Its behavior against the live service remains unverified.

To complete the official delivery: obtain the actual native NXC packaging contract/client, establish a supported architecture selection strategy within registry limits, verify access to the existing Actions secret, run the native workflow on both architectures, publish the verified immutable packages, and demonstrate anonymous `nxc install admin/mz-installer` followed by real installer/runtime execution on both targets. Until then, the requested public install command is a target UX, not a completed acceptance criterion.

## Publication follow-up

After the user authorized push and publication, the release dispatcher gained explicit `mz-installer-check` and `mz-runtime-publish` components calling the native installer workflow. Both are excluded from all legacy interpreter/TUI/doc-repo release jobs. Runtime publication remains gated by both native jobs and exact staged-payload validation, and cannot publish the unverified installer transports. Workflow YAML was parsed locally and all six Python packaging/publisher tests passed again. The existing remote branch history is preserved; no force push is used. Publication outcome will be recorded after the authorized dispatch attempt.
