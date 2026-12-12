#!/usr/bin/env python3
"""Run the same loop benchmark in Mozhi, Python, C and (when available) Rust.

Measures end-to-end process wall time (including interpreter/process startup).
Compiles C and Rust once before timing. Each result is checked against the
same expected checksum before it is included in the CSV and chart, and a
mismatching run is a hard error, never silently dropped or invented.

Workload: identical `while` loop summing 1..1,000,000 (see src/bench.mz).
Expected output: 500000500000 in every language.

Engines:
  - Mozhi   (required): the built interpreter CLI, MOZHI_BIN or ./build/mozhi
  - Python  (required): python3
  - C       (required): cc -O2
  - Rust    (optional):  rustc -O; skipped with a note when rustc is absent

Outputs (in --output dir, default alongside this script):
  results.csv      per-language mean/median/min/max over measured runs
  speed-chart.png  bar chart, lower is better

This runner complements benchmarks/compare.py (which additionally verifies
every sample against a Rust reference and supports before/after pairs).
It exists to reproduce the public Mozhi/Python/C/Rust chart on any machine
with nothing but a C compiler and Python.
"""
import argparse
import csv
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

BASE = Path(__file__).resolve().parent
SRC = BASE / "src"
EXPECTED = "500000500000"


def require(command):
    if shutil.which(command) is None:
        raise SystemExit(f"Missing required command: {command}")


def run_checked(command, label, timeout):
    try:
        p = subprocess.run(
            command, cwd=BASE, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, timeout=timeout
        )
    except subprocess.TimeoutExpired:
        raise SystemExit(f"{label} timed out: {' '.join(command)}")
    if p.returncode != 0:
        raise SystemExit(
            f"{label} failed (exit {p.returncode})\n"
            f"COMMAND: {' '.join(command)}\nSTDOUT:\n{p.stdout}\nSTDERR:\n{p.stderr}"
        )
    output_lines = [line.strip() for line in p.stdout.splitlines() if line.strip()]
    if not output_lines or output_lines[-1] != EXPECTED:
        raise SystemExit(
            f"{label} produced an unexpected result. Expected {EXPECTED}; "
            f"got {output_lines[-1] if output_lines else '<no output>'}.\n"
            f"STDOUT:\n{p.stdout}\nSTDERR:\n{p.stderr}"
        )
    return p


def measure(command, label, runs, warmups, timeout):
    for _ in range(warmups):
        run_checked(command, label, timeout)
    samples = []
    for _ in range(runs):
        t0 = time.perf_counter()
        run_checked(command, label, timeout)
        samples.append((time.perf_counter() - t0) * 1000.0)
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("-n", "--runs", type=int, default=10,
                        help="measured runs per language (default: 10)")
    parser.add_argument("--warmups", type=int, default=2,
                        help="warm-up runs per language (default: 2)")
    parser.add_argument("--timeout", type=int, default=180,
                        help="per-invocation timeout in seconds (default: 180)")
    parser.add_argument("--mozhi", default=None,
                        help="path to the Mozhi CLI (default: MOZHI_BIN or mz on PATH)")
    parser.add_argument("--output", default=str(BASE),
                        help="output directory for results.csv and speed-chart.png")
    args = parser.parse_args()
    if args.runs < 1 or args.warmups < 0:
        raise SystemExit("runs must be >= 1 and warmups must be >= 0")

    mozhi = args.mozhi or __import__("os").environ.get("MOZHI_BIN") or shutil.which("mz")
    if not mozhi or not Path(mozhi).exists() and shutil.which(mozhi) is None:
        raise SystemExit("Mozhi CLI not found: pass --mozhi, set MOZHI_BIN, or install mz")

    require("python3")
    require("cc")
    rustc = shutil.which("rustc")

    out = Path(args.output)
    out.mkdir(parents=True, exist_ok=True)

    c_bin = out / "bench-c"
    print("Compiling C benchmark (compilation excluded from timings)...")
    subprocess.run(["cc", "-O2", "-std=c11", str(SRC / "bench.c"), "-o", str(c_bin)],
                   cwd=BASE, check=True)

    commands = {
        "Mozhi": [str(mozhi), "run", str(SRC / "bench.mz")],
        "Python": ["python3", str(SRC / "bench.py")],
        "C": [str(c_bin)],
    }
    if rustc:
        rs_bin = out / "bench-rust"
        print("Compiling Rust benchmark (compilation excluded from timings)...")
        subprocess.run([rustc, "-O", str(SRC / "bench.rs"), "-o", str(rs_bin)],
                       cwd=BASE, check=True)
        commands["Rust"] = [str(rs_bin)]
    else:
        print("rustc not found: the Rust column will be omitted from this run "
              "(benchmarks/polyglot runs with all four languages on CI).")

    samples = {}
    for name, command in commands.items():
        print(f"Measuring {name}: {args.runs} runs, {args.warmups} warmups...")
        samples[name] = measure(command, name, args.runs, args.warmups, args.timeout)

    csv_path = out / "results.csv"
    with open(csv_path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["language", "runs", "mean_ms", "median_ms", "min_ms", "max_ms",
                    "checksum"])
        for name in commands:
            s = samples[name]
            w.writerow([name, len(s), f"{statistics.mean(s):.6f}",
                        f"{statistics.median(s):.6f}", f"{min(s):.6f}",
                        f"{max(s):.6f}", EXPECTED])
    print(f"Wrote {csv_path}")

    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib not available: skipping speed-chart.png (results.csv is complete).")
        return 0

    fig, ax = plt.subplots(figsize=(8, 5), constrained_layout=True)
    names = list(commands)
    means = [statistics.mean(samples[name]) for name in names]
    bars = ax.bar(names, means, color="#2563eb")
    ax.set_ylabel("mean wall-clock time (ms, lower is faster)")
    ax.set_title("Mozhi vs Python vs C{} — execution time".format(
        " vs Rust" if "Rust" in commands else ""))
    ax.grid(axis="y", alpha=0.3)
    for bar, m in zip(bars, means):
        ax.annotate(f"{m:.2f} ms", (bar.get_x() + bar.get_width() / 2, m),
                    ha="center", va="bottom", fontsize=9)
    chart = out / "speed-chart.png"
    fig.savefig(chart)
    print(f"Wrote {chart}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
