#!/usr/bin/env python3
"""perf_suite.py — reproducible Mozhi performance benchmark suite.

Compares up to three interpreter builds on identical source files and
machine settings, with warm-up runs and >= 30 measured iterations per
benchmark, output verification before timing, and per-run peak RSS from
os.wait4 rusage (VmHWM equivalent).

Usage:
    python3 bench/perf_suite.py --bin LABEL=/path/to/mozhi [--bin ...]
                                [--reps 31] [--warmup 3]
                                [--out results.json] [--table results.md]

Every .mz workload's output is verified against a recorded expected value
BEFORE any timing is accepted; a mismatch aborts that workload. Package
benchmarks run inside a generated fixture directory (pkg create/build/
verify) and the test benchmark runs `mz test` over a fixture test dir.
"""

import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))

# ----------------------------------------------------------------- workloads

MZ_WORKLOADS = {
    # name: (script, expected stdout stripped, per-rep cleanup)
    "startup":    ("startup.mz",   "", None),
    "int_arith":  ("int_arith.mz", "500000500000", None),
    "loop100k":   ("loop100k.mz",  "5000050000", None),
    "loop1m":     ("loop1m.mz",    "1000000", None),
    "funcalls":   ("funcalls.mz",  "400000", None),
    "strings":    ("strings.mz",   "20000", None),
    "jsonops":    ("jsonops.mz",   "222000", None),
    "fileio":     ("fileio.mz",    "20000", None),
}

PKG_WORKLOADS = {
    # name: (argv-in-pkgdir, prep fn)
    "pkg_build":  (["pkg", "build", "."], "rm_zip"),
    "pkg_verify": (["pkg", "verify", "."], None),
    "test_exec":  (["test", "tests"], None),
}


def create_fixture(root, mzbin):
    """Fixture package + fixture tests dir for the pkg/test benchmarks."""
    shutil.rmtree(root, ignore_errors=True)
    os.makedirs(root)
    pkgdir = os.path.join(root, "perfpkg")
    subprocess.run([mzbin, "pkg", "create", "perfpkg"], cwd=root,
                   check=True, capture_output=True)
    # a somewhat representative source file in the package
    src = os.path.join(pkgdir, "src")
    with open(os.path.join(src, "util.mz"), "w") as f:
        f.write("pub fn add(a, b) { return a + b }\n"
                "pub fn twice(x) { return x + x }\n")
    tdir = os.path.join(root, "tests")
    os.makedirs(tdir)
    with open(os.path.join(tdir, "a.test.mz"), "w") as f:
        f.write("assert_eq(1 + 1, 2, \"a\")\n"
                "assert_eq(\"x\" + \"y\", \"xy\", \"b\")\n"
                "let m = {k: 42}\nassert_eq(m.k, 42, \"c\")\n")
    with open(os.path.join(tdir, "b.test.mz"), "w") as f:
        f.write("import math\n"
                "assert_eq(math.floor(1.7), 1, \"floor\")\n"
                "assert_eq(math.abs(-2), 2, \"abs\")\n")
    return pkgdir


def run_timed(argv, cwd):
    """One measured run. Returns (wall_ms, peak_rss_kb)."""
    t0 = time.perf_counter_ns()
    # /dev/null for stdout: no terminal I/O in the measurement
    with open(os.devnull, "wb") as devnull:
        pid = os.fork()
        if pid == 0:
            os.dup2(devnull.fileno(), 1)
            os.dup2(devnull.fileno(), 2)
            try:
                if cwd:
                    os.chdir(cwd)
                os.execv(argv[0], argv)
            except Exception:
                os._exit(127)
        _, status, rusage = os.wait4(pid, 0)
    t1 = time.perf_counter_ns()
    if status != 0:
        raise RuntimeError(f"non-zero exit {status}: {' '.join(argv)}")
    wall_ms = (t1 - t0) / 1e6
    peak_kb = rusage.ru_maxrss  # Linux: KiB, resident set peak
    return wall_ms, peak_kb


def bench(argv_pattern, cwd, reps, warmup, prep=None, expect=None):
    """Warm-up + verify + N measured runs. Returns dict of stats."""
    if prep:
        prep(cwd)
    probe = argv_pattern(cwd) if callable(argv_pattern) else argv_pattern
    with open(os.devnull, "wb") as devnull:
        ok = subprocess.run(probe, cwd=cwd, capture_output=True)
    if expect is not None:
        got = ok.stdout.decode(errors="replace").strip()
        if got != expect:
            raise RuntimeError(
                f"VERIFY-FAIL {' '.join(probe)}: expected [{expect}] got [{got}]")
    if ok.returncode != 0:
        raise RuntimeError(
            f"non-zero probe exit {ok.returncode}: {' '.join(probe)}")
    for _ in range(warmup):
        if prep:
            prep(cwd)
        run_timed(probe, cwd)
    walls, peaks = [], []
    for _ in range(reps):
        if prep:
            prep(cwd)
        w, p = run_timed(probe, cwd)
        walls.append(w)
        peaks.append(p)
    return {
        "median_ms": statistics.median(walls),
        "mean_ms": statistics.mean(walls),
        "min_ms": min(walls),
        "max_ms": max(walls),
        "stdev_ms": statistics.stdev(walls) if len(walls) > 1 else 0.0,
        "median_rss_kb": statistics.median(peaks),
        "reps": reps,
        "warmup": warmup,
    }


def rm_pkg_zip(pkgdir):
    zipname = os.path.join(pkgdir, "perfpkg.mz.pkg.zip")
    if os.path.exists(zipname):
        os.remove(zipname)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", action="append", required=True,
                    help="LABEL=/abs/path/to/mozhi (repeatable)")
    ap.add_argument("--reps", type=int, default=31)
    ap.add_argument("--warmup", type=int, default=3)
    ap.add_argument("--out", default=None)
    ap.add_argument("--table", default=None)
    args = ap.parse_args()

    binaries = {}
    for spec in args.bin:
        label, _, path = spec.partition("=")
        if not label or not os.path.isabs(path):
            sys.exit(f"--bin must be LABEL=/abs/path, got {spec!r}")
        binaries[label] = path

    benchroot = os.environ.get(
        "PERF_SUITE_ROOT",
        os.path.join(os.path.dirname(HERE), "..", "bench-run-suite"))

    machine = {
        "uname": " ".join(os.uname()),
        "machine": os.uname().machine,
    }

    results = {}
    for label, mzbin in binaries.items():
        fixture_pkg = create_fixture(benchroot, mzbin)
        results[label] = {}
        # --- .mz script workloads ---
        for name, (script, expect, _cleanup) in MZ_WORKLOADS.items():
            script_path = os.path.join(HERE, script)
            results[label][name] = bench(
                [mzbin, script_path], benchroot, args.reps, args.warmup,
                expect=expect)
        # --- package / test workloads ---
        pkg_res = bench(lambda cwd: [mzbin, "pkg", "build", "."],
                        fixture_pkg, args.reps, args.warmup,
                        prep=rm_pkg_zip, expect=None)
        results[label]["pkg_build"] = pkg_res
        results[label]["pkg_verify"] = bench(
            [mzbin, "pkg", "verify", "."], fixture_pkg, args.reps,
            args.warmup)
        results[label]["test_exec"] = bench(
            [mzbin, "test", "tests"], benchroot, args.reps, args.warmup)

    if args.out:
        with open(args.out, "w") as f:
            json.dump({"machine": machine, "reps": args.reps,
                       "warmup": args.warmup, "results": results}, f, indent=2)

    # ---- report ----
    labels = list(binaries.keys())
    print(f"machine: {machine['uname']}")
    print(f"reps={args.reps} warmup={args.warmup}")
    hdr = f"{'workload':12s}" + "".join(f"{l:>22s}" for l in labels)
    print(hdr)
    print("-" * len(hdr))
    names = list(MZ_WORKLOADS.keys()) + list(PKG_WORKLOADS.keys())
    for name in names:
        row = f"{name:12s}"
        for l in labels:
            r = results[l].get(name)
            if r:
                row += f"  {r['median_ms']:10.3f}±{r['stdev_ms']:6.3f}"
        print(row)
    row = f"{'peakRSS(kb)':12s}"
    for l in labels:
        r = results[l].get("int_arith")
        if r:
            row += f"  {r['median_rss_kb']:10d} rss(int_arith)"
    print(row)

    if args.table:
        lines = ["# Benchmark results", "",
                 f"reps={args.reps}, warmup={args.warmup}, "
                 f"machine={machine['uname']}", ""]
        lines.append("| workload | " + " | ".join(
            f"{l} median ms (sd)" for l in labels) + " |")
        lines.append("|" + "---|" * (len(labels) + 1))
        for name in names:
            cells = []
            for l in labels:
                r = results[l].get(name)
                cells.append(f"{r['median_ms']:.3f} ({r['stdev_ms']:.3f})"
                             if r else "-")
            lines.append(f"| {name} | " + " | ".join(cells) + " |")
        with open(args.table, "w") as f:
            f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
