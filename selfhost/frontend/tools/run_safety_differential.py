#!/usr/bin/env python3
"""MZ-Safe Phase 1 differential: Rust normative verifier vs the Mozhi port.

Runs the frozen v2 corpus through both verifiers and fails on any verdict
or message mismatch:

  1. Rust oracle  (tools/safety_oracle, cargo, offline build) — normative
  2. Mozhi port   (selfhost/frontend/mir_safety.mz via the bootstrap
                   interpreter, safety_corpus_run.mz)

Usage:
  python3 selfhost/frontend/tools/run_safety_differential.py

Environment:
  MOZHI_BIN   interpreter binary (default <repo>/interpreter/build/mozhi)
  CARGO       cargo binary (default from PATH)
  SKIP_BUILD  set to reuse an existing oracle binary at ORACLE_BIN
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
FRONTEND = ROOT / "selfhost" / "frontend"
CORPUS = FRONTEND / "parity" / "safety"
ORACLE_DIR = FRONTEND / "tools" / "safety_oracle"
_target_dir = os.environ.get(
    "CARGO_TARGET_DIR", str(ORACLE_DIR / "target"))
ORACLE_BIN = Path(os.environ.get(
    "ORACLE_BIN", Path(_target_dir) / "release" / "safety_oracle"))
INTERP = Path(os.environ.get("MOZHI_BIN", ROOT / "interpreter" / "build" / "mozhi"))
CARGO = os.environ.get("CARGO", "cargo")


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def main():
    if not INTERP.exists():
        print(f"FAIL: interpreter not found at {INTERP}")
        return 1
    if os.environ.get("SKIP_BUILD") != "1":
        env = dict(os.environ)
        env.setdefault("CARGO_HOME", str(Path(__file__).resolve().parents[3] / "toolchain" / "cargo"))
        env.setdefault("RUSTUP_HOME", str(Path(__file__).resolve().parents[3] / "toolchain" / "rustup"))
        b = run([CARGO, "build", "--release", "--offline", "--manifest-path",
                 str(ORACLE_DIR / "Cargo.toml")], env=env)
        if b.returncode != 0:
            print("FAIL: oracle build")
            print(b.stderr)
            return 1
    rust = run([str(ORACLE_BIN), str(CORPUS)])
    if rust.returncode != 0:
        print("FAIL: oracle run")
        print(rust.stderr)
        return 1
    mz = run([str(INTERP), "safety_corpus_run.mz", str(CORPUS)], cwd=str(FRONTEND))
    if mz.returncode != 0:
        print("FAIL: mozhi verifier run")
        print(mz.stderr)
        return 1

    rust_lines = [l for l in rust.stdout.splitlines() if l.strip()]
    mz_lines = [l for l in mz.stdout.splitlines() if l.strip()]

    print(f"rust oracle verdicts: {len(rust_lines)}")
    print(f"mozhi port verdicts:  {len(mz_lines)}")

    failures = 0
    for rl, ml in zip(rust_lines, mz_lines):
        mark = "OK " if rl == ml else "DIFF"
        if rl != ml:
            failures += 1
            print(f"{mark} rust: {rl}")
            print(f"      mozhi: {ml}")
        else:
            print(f"{mark} {rl}")

    if failures or len(rust_lines) != len(mz_lines):
        print(f"DIFFERENTIAL FAILED: {failures} mismatches")
        return 1
    print("DIFFERENTIAL PASSED: Rust and Mozhi verifiers agree on every document")
    return 0


if __name__ == "__main__":
    sys.exit(main())
