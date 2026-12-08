#!/usr/bin/env python3
"""Native backend benchmark: Rust engine vs the Mozhi-written backend.

Measures, with repeats (spec section 11: never claim an improvement from a
single run):
    - run time (median of N reps) of the Rust JIT engine and of native
      executables produced by the Mozhi backend at O0/O1/O2/O3 (x86_64),
    - backend compile wall time per level,
    - executable size per level.

Programs are the existing integer-subset benches from bench/ so the numbers
stay comparable with the repository's other benchmark scripts.

Usage: python3 bench/native_backend_compare.py [--reps 3]
Environment:
    MZ_BIN     Rust toolchain binary (default target/debug/mz from repo root)
"""
import argparse
import os
import resource
import statistics
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MZ = Path(os.environ.get("MZ_BIN", ROOT / "target/debug/mz"))

PROGRAMS = ["int_arith", "loop1m", "funcalls", "recursion"]


def median(values):
    return statistics.median(values) if values else float("nan")


def time_run(cmd, cwd=None):
    """Wall-clock one execution; returns (seconds, rc)."""
    t0 = time.perf_counter()
    r = subprocess.run(cmd, capture_output=True, cwd=cwd, timeout=600)
    return time.perf_counter() - t0, r.returncode


def maxrss_run(cmd, cwd=None):
    """Run once; return (seconds, rc, maxrss_kib_delta)."""
    before = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
    t0 = time.perf_counter()
    r = subprocess.run(cmd, capture_output=True, cwd=cwd, timeout=600)
    after = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
    return time.perf_counter() - t0, r.returncode, max(after, before)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reps", type=int, default=3)
    args = ap.parse_args()
    reps = max(1, args.reps)

    work = Path("/tmp/mz-backend-bench")
    work.mkdir(exist_ok=True)

    rows = []
    for name in PROGRAMS:
        src = ROOT / "bench" / f"{name}.mz"
        mir = work / f"{name}.mir.json"
        r = subprocess.run([str(MZ), "export", str(src), "-o", str(mir)],
                           capture_output=True)
        if r.returncode != 0:
            print(f"{name}: export failed, skipped: {r.stderr.decode()[:120]}")
            continue

        # --- reference: the Rust engine's JIT image -------------------------
        rust_exe = work / f"{name}-rust"
        t0 = time.perf_counter()
        rb = subprocess.run([str(MZ), "build", str(src), "--backend=rust",
                             "-o", str(rust_exe)], capture_output=True, cwd=str(ROOT))
        rust_build_s = time.perf_counter() - t0
        rust_times = []
        if rb.returncode == 0 and rust_exe.exists():
            for _ in range(reps):
                s, rc = time_run([str(rust_exe)])
                if rc == 0:
                    rust_times.append(s)
        rust_size = rust_exe.stat().st_size if rust_exe.exists() else 0

        # --- Mozhi-written backend, one executable per level ----------------
        moz = {}
        for opt in ("O0", "O1", "O2", "O3"):
            exe = work / f"{name}-{opt}"
            t0 = time.perf_counter()
            mb = subprocess.run(
                [str(MZ), "build", str(src), "--backend=mozhi",
                 "--target=x86_64", "--mode=native", "-o", str(exe)],
                capture_output=True, cwd=str(ROOT),
                env={**os.environ, "MOZHI_INTERPRETER": str(ROOT / "interpreter/build/mozhi")})
            compile_s = time.perf_counter() - t0
            if mb.returncode != 0:
                moz[opt] = None
                continue
            times = []
            for _ in range(reps):
                s, rc = time_run([str(exe)])
                if rc == 0:
                    times.append(s)
            _, _, rss = maxrss_run([str(exe)])
            moz[opt] = {
                "run": median(times),
                "compile": compile_s,
                "size": exe.stat().st_size,
                "rss": rss,
            }

        rows.append({
            "name": name,
            "rust_run": median(rust_times),
            "rust_build": rust_build_s,
            "rust_size": rust_size,
            "moz": moz,
        })

    print(f"benchmarks: {', '.join(PROGRAMS)} — x86_64, median of {reps} runs")
    print(f"{'program':<12} {'engine':<16} {'run(s)':>9} {'build(s)':>9} {'size(KiB)':>10} {'rss(KiB)':>9}")
    for row in rows:
        print(f"{row['name']:<12} {'rust (JIT)':<16} {row['rust_run']:>9.3f} {row['rust_build']:>9.2f} {row['rust_size']/1024:>10.0f} {'-':>9}")
        for opt in ("O0", "O1", "O2", "O3"):
            m = row["moz"].get(opt)
            if m:
                print(f"{'':<12} {'mozhi ' + opt:<16} {m['run']:>9.3f} {m['compile']:>9.2f} {m['size']/1024:>10.0f} {m['rss']:>9.0f}")
            else:
                print(f"{'':<12} {'mozhi ' + opt:<16} {'FAILED':>9}")


if __name__ == "__main__":
    main()
