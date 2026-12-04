#!/usr/bin/env python3
"""Example B — a Python application that runs a Mozhi program and receives
its result through the ctypes binding.

The Mozhi side computes and prints; the host captures the printed result:

    # program.mz
    echo(6 * 7)

Build the package once with the CLI:
    mz build program.mz --format mzx --mode portable -o program.mzx

Run this example (MOZHI_ENGINE_LIB points at the built engine):
    MOZHI_ENGINE_LIB=<repo>/target/release/libmozhi_engine.so \
        python3 python-app.py program.mzx
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "python"))

from mozhi import MozhiError, Runtime  # noqa: E402


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} program.mzx", file=sys.stderr)
        return 64

    try:
        with Runtime.load_file(sys.argv[1]) as runtime:
            print(f"engine ABI: {runtime.abi_version}")
            result = runtime.run()
            print(f"Mozhi said: {result.output}", end="")
    except (MozhiError, OSError) as exc:
        print(f"Mozhi error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
