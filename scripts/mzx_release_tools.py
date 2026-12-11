#!/usr/bin/env python3
"""mzx_release_tools.py — CI helpers for MZX library module releases.

Subcommands:
  validate-meta <mozhi.toml> <github-ref> [--env-file PATH]
      Read and validate the binary release configuration, write a
      build-meta.env file, and enforce tag/version agreement for v* tags.
  detect-language <mozhi.toml>
      Print the [build] language id ("" when unset).
  release-manifest <name> <version> <artifact> <sha256> <platform>
      Print the release-manifest.json document.

Exit code 0 = OK; any non-zero aborts the workflow. Never executes
package code.
"""
import json
import os
import re
import sys


def read_section(text: str, name: str) -> str:
    m = re.search(rf"(?ms)^\[{re.escape(name)}\]\s*$(.*?)(?=^\[|\Z)", text)
    return m.group(1) if m else ""


def read_value(text: str, section: str, key: str) -> str:
    body = read_section(text, section)
    m = re.search(rf'^{key}\s*=\s*(?:"([^"]*)"|\'([^\']*)\'|([^\s#]+))',
                  body, re.M)
    if not m:
        return ""
    for g in m.groups():
        if g is not None:
            return g
    return ""


def cmd_validate_meta(argv: list[str]) -> int:
    if len(argv) < 2:
        print("usage: validate-meta <mozhi.toml> <github-ref> [--env-file PATH]",
              file=sys.stderr)
        return 2
    manifest, github_ref = argv[0], argv[1]
    env_file = argv[argv.index("--env-file") + 1] if "--env-file" in argv else None
    try:
        text = open(manifest, encoding="utf-8").read()
    except OSError as e:
        print(f"::error::cannot read {manifest}: {e}", file=sys.stderr)
        return 1

    name = read_value(text, "package", "name")
    version = read_value(text, "package", "version")
    if not re.fullmatch(r"[a-z0-9_\-]{1,64}", name or ""):
        print(f"::error::invalid [package] name: {name!r}", file=sys.stderr)
        return 1
    if not re.fullmatch(r"\d+\.\d+\.\d+(-[0-9A-Za-z.]+)?", version or ""):
        print(f"::error::invalid [package] version: {version!r}", file=sys.stderr)
        return 1
    if read_value(text, "release", "enabled").lower() != "true":
        print('::error::[release] enabled must be true for an MZX release',
              file=sys.stderr)
        return 1
    if read_value(text, "release", "format") != "mzx":
        print('::error::[release] format must be "mzx"', file=sys.stderr)
        return 1
    artifact = read_value(text, "release", "artifact") or f"{name}.mzx"
    if not re.fullmatch(r"[A-Za-z0-9._\-]+\.mzx", artifact):
        print(f"::error::invalid [release] artifact: {artifact!r}", file=sys.stderr)
        return 1
    module = read_value(text, "mzx", "module")
    if not re.fullmatch(r"[A-Za-z0-9_]{1,128}", module or ""):
        print(f"::error::invalid [mzx] module: {module!r}", file=sys.stderr)
        return 1
    exports = re.findall(
        r'^([A-Za-z0-9_]+)\s*=\s*("variadic"|-?\d+)',
        read_section(text, "mzx.exports"), re.M)
    if not exports:
        print("::error::[mzx.exports] must declare at least one export",
              file=sys.stderr)
        return 1

    tag = github_ref[10:] if github_ref.startswith("refs/tags/") else ""
    if tag:
        if not re.fullmatch(r"v\d+\.\d+\.\d+(-[0-9A-Za-z.]+)?", tag):
            print(f"::error::release tag {tag!r} must look like v1.0.0",
                  file=sys.stderr)
            return 1
        if tag[1:] != version:
            print(f"::error::tag {tag} does not match manifest version {version}",
                  file=sys.stderr)
            return 1

    if env_file:
        with open(env_file, "w", encoding="utf-8") as fh:
            fh.write(f"name={name}\nversion={version}\n"
                     f"artifact={artifact}\nmodule={module}\n")
    print(f"validated: {name} {version} -> {artifact} (module {module}, "
          f"{len(exports)} export(s))")
    return 0


def cmd_detect_language(argv: list[str]) -> int:
    if not argv:
        print("usage: detect-language <mozhi.toml>", file=sys.stderr)
        return 2
    text = open(argv[0], encoding="utf-8").read()
    lang = read_value(text, "build", "language").lower()
    if lang and lang not in ("c", "cpp", "c++", "rust", "go"):
        print(f"::warning::unknown [build] language '{lang}' — "
              f"set build_command explicitly", file=sys.stderr)
    print(lang)
    return 0


def cmd_release_manifest(argv: list[str]) -> int:
    if len(argv) != 5:
        print("usage: release-manifest <name> <version> <artifact> <sha256> "
              "<platform>", file=sys.stderr)
        return 2
    name, version, artifact, sha, platform = argv
    doc = {
        "name": name,
        "version": version,
        "abi": 1,
        "platform": platform,
        "artifact": artifact,
        "artifact_sha256": sha,
        "format": "MZXL/1",
    }
    print(json.dumps(doc, indent=2))
    return 0


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    cmd, rest = sys.argv[1], sys.argv[2:]
    if cmd == "validate-meta":
        return cmd_validate_meta(rest)
    if cmd == "detect-language":
        return cmd_detect_language(rest)
    if cmd == "release-manifest":
        return cmd_release_manifest(rest)
    print(f"unknown subcommand: {cmd}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
