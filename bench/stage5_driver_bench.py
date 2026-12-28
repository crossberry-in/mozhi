#!/usr/bin/env python3
# Stage 5 (tera mission) — driver performance comparison harness.
#
# Compares the self-hosted compiler driver's compile path on the pinned
# v3.20.0 baseline tree against the experimental v3.20.0-tera tree:
#   - same hardware, same workloads, warm-up runs, 31 repetitions,
#     median measurement, output validation on every rep (a rep with the
#     wrong output is discarded and reported — never measured as success).
# The baseline is the pinned tag checkout; its tree's own
# selfhost/frontend driver is used (the pre-tera stage-5 driver), so the
# delta measures exactly what this stage changed (new import closure of
# the driver + the fs byte-I/O substrate addition), nothing else.
#
# Usage: bench/stage5_driver_bench.py <baseline-repo-dir> <experimental-repo-dir> [--json OUT]
# Both repos must have interpreter/build/mozhi built.

import argparse
import json
import os
import statistics
import subprocess
import sys
import time

REPS = 31
WARMUP = 3

WORKLOADS = [
    # (name, relative-source, expect-substring)
    ("driver_startup", None, "usage: mzc.mz"),
    ("check_p01", "parity/p01_arith.mz", "checked (self-hosted scalar profile)"),
    ("check_p10", "parity/p10_multi.mz", "checked (self-hosted scalar profile)"),
    ("check_parser", None, None),  # filled below: parser.mz hits the profile gate
]


def run_one(mozhi_bin, fe_dir, workload, out_dir):
    """One driver invocation. Returns (seconds, valid_output)."""
    if workload == "driver_startup":
        cmd = [mozhi_bin, "mzc.mz"]
        expect = "usage: mzc.mz"
        artifact = None
    elif workload == "check_parser":
        cmd = [mozhi_bin, "mzc.mz", "check", "parser.mz"]
        expect = "unsupported construct in the scalar MIR profile"
        artifact = None
    elif workload.startswith("check_"):
        src = workload.replace("check_", "") + ".mz"
        cmd = [mozhi_bin, "mzc.mz", "check", "parity/" + src]
        expect = "checked (self-hosted scalar profile)"
        artifact = None
    elif workload.startswith("build_"):
        src = workload.replace("build_", "") + ".mz"
        out = os.path.join(out_dir, workload + ".mir.json")
        cmd = [mozhi_bin, "mzc.mz", "build", "parity/" + src, "-o", out]
        expect = "built "
        artifact = out
    else:
        raise SystemExit("unknown workload " + workload)

    t0 = time.perf_counter()
    proc = subprocess.run(cmd, cwd=fe_dir, capture_output=True, text=True)
    elapsed = time.perf_counter() - t0
    valid = expect in (proc.stdout + proc.stderr)
    if not valid:
        return elapsed, False
    if artifact is not None and not os.path.exists(artifact):
        return elapsed, False
    return elapsed, True


def measure(mozhi_bin, fe_dir, workloads, out_dir):
    results = {}
    for w in workloads:
        for _ in range(WARMUP):
            run_one(mozhi_bin, fe_dir, w, out_dir)
        times = []
        invalid = 0
        for _ in range(REPS):
            elapsed, ok = run_one(mozhi_bin, fe_dir, w, out_dir)
            if ok:
                times.append(elapsed)
            else:
                invalid += 1
        if times:
            results[w] = {
                "median_s": statistics.median(times),
                "min_s": min(times),
                "max_s": max(times),
                "reps": len(times),
                "invalid_reps": invalid,
            }
        else:
            results[w] = {"reps": 0, "invalid_reps": invalid, "median_s": None}
    return results


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("baseline")
    ap.add_argument("experimental")
    ap.add_argument("--json", dest="json_out", default=None)
    args = ap.parse_args()

    base_bin = os.path.join(args.baseline, "interpreter", "build", "mozhi")
    exp_bin = os.path.join(args.experimental, "interpreter", "build", "mozhi")
    for b in (base_bin, exp_bin):
        if not os.path.exists(b):
            raise SystemExit("missing binary: " + b)
    base_fe = os.path.join(args.baseline, "selfhost", "frontend")
    exp_fe = os.path.join(args.experimental, "selfhost", "frontend")
    base_ver = subprocess.run([base_bin, "version"], capture_output=True, text=True).stdout.strip()
    exp_ver = subprocess.run([exp_bin, "version"], capture_output=True, text=True).stdout.strip()

    workloads = ["driver_startup", "check_p01_arith", "check_p10_multi",
                 "check_parser", "build_p05_logic"]
    os.makedirs("/tmp/stage5-bench", exist_ok=True)
    print(f"baseline: {base_ver} @ {args.baseline}")
    print(f"experimental: {exp_ver} @ {args.experimental}")
    print(f"reps={REPS} warmup={WARMUP}, median, output-validated\n")

    base_res = measure(base_bin, base_fe, workloads, "/tmp/stage5-bench/base")
    exp_res = measure(exp_bin, exp_fe, workloads, "/tmp/stage5-bench/exp")

    rows = []
    for w in workloads:
        b, e = base_res[w]["median_s"], exp_res[w]["median_s"]
        if b is None or e is None:
            print(f"{w:18s}  baseline={b} experimental={e}  (invalid reps)")
            continue
        delta = (e - b) / b * 100.0
        rows.append({"workload": w, "baseline_s": b, "experimental_s": e,
                     "delta_pct": delta,
                     "baseline": base_res[w], "experimental": exp_res[w]})
        print(f"{w:18s}  baseline {b*1000:8.1f} ms   experimental {e*1000:8.1f} ms   delta {delta:+6.1f}%")

    if args.json_out:
        with open(args.json_out, "w") as f:
            json.dump({"baseline_version": base_ver, "experimental_version": exp_ver,
                       "reps": REPS, "warmup": WARMUP, "rows": rows}, f, indent=2)
        print("\njson written:", args.json_out)


if __name__ == "__main__":
    main()
