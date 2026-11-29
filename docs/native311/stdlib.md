# Mozhi 3.11.0 — Standard library status

Status: experimental native profile; unsupported features are explicitly labeled.

Only single-argument echo/print are native intrinsics, emitting scalar values
with newline and legacy float formatting. They require stdout capability.
CLI source input via `mz -` / `mz run -` is now native; see [stdin](stdin.md).
A script-level stdin-reading API, fs, time/system, network and collection/string
APIs are not yet native. Shell permission is not implemented; see [shell](shell.md).
Existing 3.10 standard library modules are not silently imported or emulated.

Example:
```mozhi
echo(42) print(false)
```

Expected output:
```text
42
false
```

## Requested scripting modules: not implemented yet

| Module | Current native status |
| --- | --- |
| `shell` | No subprocess API or `--allow-shell` switch |
| `http` | No HTTP/HTTPS client or redirect/TLS configuration |
| `json` | No language-level JSON parse/stringify or dynamic objects |
| `base64` | No encoder/decoder or binary byte value |
| `fs` | No language-level file operations |
| `pathlib` | No path object or path operations |

Arrays, dictionaries, property/index access, dynamic strings, null, imports and
try/catch require coordinated compiler/MIR/runtime changes before these APIs can
be exposed. The 3.10 modules are not a fallback. HTTP/JSON/Base64 downloads, Git
commands, archive processing and package-install automation cannot yet be run as
native scripts. The phase report is [native scripting implementation](../NATIVE_311_SCRIPTING_REPORT.md).
