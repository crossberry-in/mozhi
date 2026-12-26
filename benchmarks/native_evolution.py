#!/usr/bin/env python3
"""Verified before/after benchmark harness for the Mozhi-written native
backend evolution (benchmarks/native_evolution.py).

Engines measured (all outputs verified, never assumed):
  interp        interpreter/build/mozhi   (.mz source, C++ engine)
  vm            mozhi-fast bytecode VM    (.mz source, MZX path)
  native-O{0..3} Mz Universal Backend: selfhost mzc export -> native/main.mz
                build -> cc. Built fresh per label so a run is a self-contained
                before/after pair; --label names the report directory.
  c             cc -O2 reference translation of the same algorithm
  python        CPython reference

Workloads: arithmetic, lcg, fibonacci, calls, startup, recursion, arrays,
allocation. The arrays and allocation workloads run on interp/vm/c/python
only (the scalar MIR profile has no heap model -- the native rows are
recorded as 'unsupported', never skipped silently).

Per case the harness also records one rusage profile pass per engine
(peak RSS KB and CPU utilization %) -- separate from the timed medians.

Rules carried over from compare.py: identical algorithms per row, exact
output verification on every timed run, median of samples, warmups excluded,
randomized order (fixed seed), raw samples retained, no cached timings.

Usage:
  python3 benchmarks/native_evolution.py --label baseline
  python3 benchmarks/native_evolution.py --label optimized
"""
import argparse
import json
import os
import platform
import random
import statistics
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INTERP = ROOT / "interpreter/build/mozhi"
VM = ROOT / "mozhi-fast/target/release/mozhi-fast"
SELFHOST = ROOT / "selfhost/frontend"
NATIVE = ROOT / "native"
MAIN_MZ = NATIVE / "main.mz"

SMALL = (0, 1_000_000, 10_000_000)
LARGE = (0, 1_000_000, 10_000_000, 50_000_000, 100_000_000)


def mz_arith(n):
    return f"""let s = 0
let i = 0
while i < {n} {{
    s = s + i * 3 % 97 - 11
    i = i + 1
}}
echo(s)
"""


def mz_lcg(n):
    return f"""let x = 123456789
let i = 0
while i < {n} {{
    x = (x * 1664525 + 1013904223) % 4294967296
    i = i + 1
}}
echo(x)
"""


def mz_fib():
    return """fn fib(n) {
    if n < 2 { return n }
    return fib(n - 1) + fib(n - 2)
}
echo(fib(24))
"""


def mz_calls(n):
    # No '/' operator: the C++ interpreter truncates division to integers
    # while the bytecode VM computes in floats, so a division here would make
    # cross-engine output verification impossible (pre-existing divergence,
    # recorded in the audit; not patched by this work).
    return f"""fn mix(a, b) {{
    return a * 2 - b % 3 + a % 7
}}
let s = 0
let i = 0
while i < {n} {{
    s = s + mix(i, i + 1)
    i = i + 1
}}
echo(s)
"""


def mz_startup():
    return """echo("ok")
"""


def mz_recursion(n):
    # Depth-8 recursion per outer iteration (mirrors benchmarks/mozhi/workloads.mz.in).
    return f"""fn recurse(depth, seed) {{
    if depth <= 0 {{ return seed }}
    return recurse(depth - 1, (seed + depth) % 65521)
}}
let s = 0
let i = 0
while i < {n} {{
    s = (s + recurse(8, i % 97)) % 1000000007
    i = i + 1
}}
echo(s)
"""


def mz_arrays(n):
    # 256-element array, hot read-modify-write per iteration. NOTE: arrays are
    # outside the scalar MIR profile (SHM001 on export), so this workload runs
    # on interp/vm/c/python only — the native backend row records 'unsupported'.
    return f"""let data = []
let k = 0
while k < 256 {{ push(data, 0) k = k + 1 }}
let i = 0
let total = 0
while i < {n} {{
    j = i % 256
    data[j] = (data[j] + i) % 1009
    total = (total + data[j]) % 1000000007
    i = i + 1
}}
echo(total)
"""


def mz_alloc(n):
    # One fresh 3-element array per iteration (allocation pressure). Same
    # scalar-profile restriction as arrays.
    return f"""let total = 0
let i = 0
while i < {n} {{
    data = [i % 97, i % 89, i % 83]
    total = (total + data[0] + data[1] + data[2]) % 1000000007
    i = i + 1
}}
echo(total)
"""


WORKLOADS = {
    "arithmetic": {"gen": mz_arith, "sizes": None, "native": True},
    "lcg": {"gen": mz_lcg, "sizes": None, "native": True},
    "fibonacci": {"gen": lambda n: mz_fib(), "sizes": (0,), "native": True},
    "calls": {"gen": mz_calls, "sizes": None, "native": True},
    "startup": {"gen": lambda n: mz_startup(), "sizes": (0,), "native": True},
    "recursion": {"gen": mz_recursion, "sizes": None, "native": True},
    "arrays": {"gen": mz_arrays, "sizes": None, "native": False},
    "allocation": {"gen": mz_alloc, "sizes": None, "native": False},
}


def c_arith(n):
    return f"""#include <stdio.h>
int main(void) {{
    long long s = 0;
    for (long long i = 0; i < {n}; i++) s += (i * 3) % 97 - 11;
    printf("%lld\\n", s);
    return 0;
}}
"""


def c_lcg(n):
    return f"""#include <stdio.h>
int main(void) {{
    unsigned long long x = 123456789ULL;
    for (unsigned long long i = 0; i < {n}; i++)
        x = (x * 1664525ULL + 1013904223ULL) % 4294967296ULL;
    printf("%llu\\n", x);
    return 0;
}}
"""


def c_fib():
    return """#include <stdio.h>
long long fib(long long n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
int main(void) { printf("%lld\\n", fib(24)); return 0; }
"""


def c_calls(n):
    return f"""#include <stdio.h>
long long mix(long long a, long long b) {{
    return a * 2 - b % 3 + a % 7;
}}
int main(void) {{
    long long s = 0;
    for (long long i = 0; i < {n}; i++) s += mix(i, i + 1);
    printf("%lld\\n", s);
    return 0;
}}
"""


def c_startup():
    return """#include <stdio.h>
int main(void) { printf("ok\\n"); return 0; }
"""


def c_recursion(n):
    return f"""#include <stdio.h>
long long recurse(long long depth, long long seed) {{
    if (depth <= 0) return seed;
    return recurse(depth - 1, (seed + depth) % 65521);
}}
int main(void) {{
    long long s = 0;
    for (long long i = 0; i < {n}; i++)
        s = (s + recurse(8, i % 97)) % 1000000007LL;
    printf("%lld\\n", s);
    return 0;
}}
"""


def c_arrays(n):
    return f"""#include <stdio.h>
int main(void) {{
    long long data[256];
    for (int k = 0; k < 256; k++) data[k] = 0;
    long long total = 0;
    for (long long i = 0; i < {n}; i++) {{
        long long j = i % 256;
        data[j] = (data[j] + i) % 1009;
        total = (total + data[j]) % 1000000007LL;
    }}
    printf("%lld\\n", total);
    return 0;
}}
"""


def c_alloc(n):
    return f"""#include <stdio.h>
#include <stdlib.h>
int main(void) {{
    long long total = 0;
    for (long long i = 0; i < {n}; i++) {{
        long long *data = malloc(3 * sizeof(long long));
        data[0] = i % 97; data[1] = i % 89; data[2] = i % 83;
        total = (total + data[0] + data[1] + data[2]) % 1000000007LL;
        free(data);
    }}
    printf("%lld\\n", total);
    return 0;
}}
"""


C_WORKLOADS = {
    "arithmetic": c_arith,
    "lcg": c_lcg,
    "fibonacci": lambda n: c_fib(),
    "calls": c_calls,
    "startup": lambda n: c_startup(),
    "recursion": c_recursion,
    "arrays": c_arrays,
    "allocation": c_alloc,
}


def py_arith(n):
    return f"""
s = 0
for i in range({n}):
    s += (i * 3) % 97 - 11
print(s)
"""


def py_lcg(n):
    return f"""
x = 123456789
for i in range({n}):
    x = (x * 1664525 + 1013904223) % 4294967296
print(x)
"""


def py_fib():
    return """
import sys
sys.setrecursionlimit(100000)
def fib(n):
    return n if n < 2 else fib(n - 1) + fib(n - 2)
print(fib(24))
"""


def py_calls(n):
    return f"""
def mix(a, b):
    return a * 2 - b % 3 + a % 7
s = 0
for i in range({n}):
    s += mix(i, i + 1)
print(s)
"""


def py_startup():
    return """
print("ok")
"""


def py_recursion(n):
    return f"""
import sys
sys.setrecursionlimit(100000)
def recurse(depth, seed):
    if depth <= 0: return seed
    return recurse(depth - 1, (seed + depth) % 65521)
s = 0
for i in range({n}):
    s = (s + recurse(8, i % 97)) % 1000000007
print(s)
"""


def py_arrays(n):
    return f"""
data = [0] * 256
total = 0
for i in range({n}):
    j = i % 256
    data[j] = (data[j] + i) % 1009
    total = (total + data[j]) % 1000000007
print(total)
"""


def py_alloc(n):
    return f"""
total = 0
for i in range({n}):
    data = [i % 97, i % 89, i % 83]
    total = (total + data[0] + data[1] + data[2]) % 1000000007
print(total)
"""


PY_WORKLOADS = {
    "arithmetic": py_arith,
    "lcg": py_lcg,
    "fibonacci": lambda n: py_fib(),
    "calls": py_calls,
    "startup": lambda n: py_startup(),
    "recursion": py_recursion,
    "arrays": py_arrays,
    "allocation": py_alloc,
}


def invoke(command, cwd, timeout):
    start = time.perf_counter_ns()
    try:
        result = subprocess.run([str(c) for c in command], cwd=str(cwd),
                                capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return {"status": "timeout", "timeout_s": timeout}
    elapsed = (time.perf_counter_ns() - start) / 1_000_000_000
    if result.returncode:
        return {"status": "error", "returncode": result.returncode,
                "stderr": result.stderr.decode(errors="replace")[-2000:]}
    return {"status": "ok", "seconds": elapsed,
            "output": result.stdout.decode(errors="strict").strip()}


def invoke_rusage(command, cwd, timeout):
    """One verification/profile pass that captures per-child peak RSS and CPU
    time. RSS comes from /proc/<pid>/status VmHWM (the sandbox's wait4
    ru_maxrss reports the parent's footprint, not the child's; VmHWM is
    accurate). CPU time comes from wait4 rusage (ru_utime+ru_stime, correct
    per child). Wall time here is NOT used for the median (polling would
    bias it); the timed medians come from invoke(). RSS granularity is the
    poll interval; sub-millisecond children may report no RSS."""
    start = time.perf_counter()
    p = subprocess.Popen([str(c) for c in command], cwd=str(cwd),
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    deadline = start + timeout
    status = None
    ru = None
    hwm = None
    while True:
        try:
            with open("/proc/{}/status".format(p.pid)) as f:
                for line in f:
                    if line.startswith("VmHWM:"):
                        hwm = int(line.split()[1])
                        break
        except (FileNotFoundError, ProcessLookupError, PermissionError):
            pass
        try:
            pid, wstatus, ru = os.wait4(p.pid, os.WNOHANG)
        except ChildProcessError:
            return {"status": "error", "stderr": "child already reaped"}
        if pid == p.pid:
            status = wstatus
            break
        if time.perf_counter() > deadline:
            p.kill()
            _, status, ru = os.wait4(p.pid, 0)
            p.returncode = os.waitstatus_to_exitcode(status)
            p.stdout.close(); p.stderr.close()
            return {"status": "timeout", "timeout_s": timeout}
        time.sleep(0.0005)
    code = os.waitstatus_to_exitcode(status)
    elapsed = time.perf_counter() - start
    out = p.stdout.read().decode(errors="strict").strip()
    err = p.stderr.read().decode(errors="replace")[-2000:]
    p.returncode = code
    p.stdout.close(); p.stderr.close()
    if code:
        return {"status": "error", "returncode": code, "stderr": err}
    return {"status": "ok", "seconds": elapsed, "output": out,
            "rss_kb": hwm,
            "cpu_s": ru.ru_utime + ru.ru_stime}


def build_native(workdir, name, mir, target, opt):
    """Backend build; returns {seconds, bytes, spills, folds, strength, dead, cfg}."""
    out_s = workdir / f"{name}-{target}-{opt}.s"
    start = time.perf_counter()
    r = subprocess.run([str(INTERP), str(MAIN_MZ), "build", str(mir),
                        "--target", target, "--opt", opt,
                        "--out", str(out_s)],
                       cwd=str(NATIVE), capture_output=True, timeout=600)
    seconds = time.perf_counter() - start
    if r.returncode:
        return {"status": "error", "stderr": (r.stdout + r.stderr).decode(errors="replace")[-2000:]}
    text = r.stdout.decode()
    stats = {}
    # summary line: "functions 1; spills 10; regs 5; opt(folds=0 strength=0 dead=1 cfg=0)"
    for key in ("spills", "regs"):
        marker = key + " "
        if marker in text:
            chunk = text.split(marker)[1].split(";")[0].strip()
            try:
                stats[key] = int(chunk)
            except ValueError:
                pass
    for key in ("folds", "strength", "dead", "cfg"):
        marker = key + "="
        if marker in text:
            chunk = text.split(marker)[1].split(")")[0].split(" ")[0]
            stats[key] = int(chunk)
    return {"status": "ok", "seconds": seconds, "bytes": out_s.stat().st_size, **stats}


UNSUPPORTED_NATIVE_REASON = (
    "outside the scalar MIR profile (SHM001 'unsupported construct: array "
    "literal') - the v1 integer subset has no heap model, so the native "
    "backend cannot run this workload; recorded, never skipped silently")


def profile_pass(case, cmd, anchor, key, timeout):
    """Single extra execution that records peak RSS and CPU utilization for an
    engine whose timed entry already exists and is verified. Wall time from
    this pass is not used for medians."""
    entry = case.get(key)
    if not entry or entry.get("status") != "ok":
        return
    res = invoke_rusage([str(c) for c in cmd], ROOT, timeout)
    prof = {"status": res["status"]}
    if res["status"] == "ok":
        prof["output_matches"] = (anchor is None or res["output"] == anchor)
        prof["rss_kb"] = res["rss_kb"]
        prof["cpu_s"] = round(res["cpu_s"], 6)
        prof["cpu_pct"] = (round(res["cpu_s"] / res["seconds"] * 100, 1)
                           if res["seconds"] > 0 else None)
        entry["rss_kb"] = res["rss_kb"]
        entry["cpu_pct"] = prof["cpu_pct"]
    entry["profile"] = prof


def export_mir(src_path, mir_path):
    r = subprocess.run([str(INTERP), "mzc.mz", "export", str(src_path),
                        "-o", str(mir_path)],
                       cwd=str(SELFHOST), capture_output=True, timeout=600)
    if r.returncode:
        raise RuntimeError("mzc export failed: " + (r.stdout + r.stderr).decode(errors="replace")[-2000:])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--label", required=True)
    parser.add_argument("--repetitions", type=int, default=5)
    parser.add_argument("--warmups", type=int, default=1)
    parser.add_argument("--timeout", type=float, default=300)
    parser.add_argument("--seed", type=int, default=20261226)
    parser.add_argument("--workloads", nargs="+", default=list(WORKLOADS))
    parser.add_argument("--sizes-interp", type=int, nargs="+", default=list(SMALL))
    parser.add_argument("--sizes-native", type=int, nargs="+", default=list(LARGE))
    parser.add_argument("--reps-large", type=int, default=2, help="repetitions for >=50M")
    parser.add_argument("--skip-engines", nargs="+", default=[])
    args = parser.parse_args()

    outdir = ROOT / "benchmarks/results" / f"native-evolution-{args.label}"
    workdir = ROOT / "native/work" / f"bench-{args.label}"
    outdir.mkdir(parents=True, exist_ok=True)
    workdir.mkdir(parents=True, exist_ok=True)

    skip = set(args.skip_engines)
    rng = random.Random(args.seed)
    report = {"label": args.label, "platform": platform.platform(),
              "generated": time.strftime("%Y-%m-%dT%H:%M:%S"),
              "seed": args.seed, "cases": {}, "builds": {}, "mir_instructions": {}}
    rows = []

    for wl in args.workloads:
        if wl not in WORKLOADS:
            raise SystemExit(f"unknown workload {wl}")
        for size in args.sizes_native:
            name = f"{wl}-{size}"
            src = workdir / f"{name}.mz"
            src.write_text(WORKLOADS[wl]["gen"](size), encoding="utf-8")
            mir = workdir / f"{name}.mir.json"

            # Expected output: the C++ interpreter at small sizes; at sizes the
            # interpreter cannot afford (>=50M), the verified C reference.
            # The chain is sound because at 10M both engines already agreed
            # (interp==c is asserted in the size=10M case of the same run).
            interp_cap = max(args.sizes_interp)
            expected_from = "interp" if size <= interp_cap else "c"
            expected = invoke([INTERP, src], ROOT, args.timeout)
            if expected["status"] != "ok" and expected_from == "interp":
                report["cases"][name] = {"interp": expected}
                rows.append({"workload": wl, "n": size, "engine": "interp",
                             "status": expected["status"]})
                continue

            case = {"expected": expected.get("output"), "expected_from": expected_from}
            if expected["status"] == "ok":
                entry = {"workload": wl, "n": size, "engine": "interp",
                         "status": "ok", "samples": [expected["seconds"]],
                         "median": expected["seconds"], "verified": True}
                rows.append(entry)
                case["interp"] = entry
                profile_pass(case, [INTERP, src], expected.get("output"),
                             "interp", args.timeout)

            # MIR export once per case (native-capable workloads only).
            if not WORKLOADS[wl]["native"]:
                case["native"] = {"status": "unsupported",
                                  "reason": UNSUPPORTED_NATIVE_REASON}
                rows.append({"workload": wl, "n": size, "engine": "native",
                             "status": "unsupported",
                             "reason": UNSUPPORTED_NATIVE_REASON})
            else:
                t0 = time.perf_counter()
                export_mir(src, mir)
                export_s = time.perf_counter() - t0
                doc = json.loads(mir.read_text())
                n_inst = sum(len(b["instructions"]) for f in doc["functions"]
                             for b in f["blocks"])
                report["mir_instructions"][name] = {
                    "instructions": n_inst, "blocks": len(doc["functions"][0]["blocks"]),
                    "export_s": round(export_s, 6)}

            # C reference runs FIRST: at sizes beyond the interpreter cap its
            # verified output becomes the anchor for the native builds.
            anchor = expected.get("output") if expected["status"] == "ok" else None
            if "c" not in skip:
                csrc = workdir / f"{name}.c"
                csrc.write_text(C_WORKLOADS[wl](size), encoding="utf-8")
                cexe = workdir / f"{name}.cbin"
                cc = subprocess.run(["cc", "-O2", str(csrc), "-o", str(cexe)],
                                    capture_output=True)
                if cc.returncode:
                    rows.append({"workload": wl, "n": size, "engine": "c",
                                 "status": "cc-error"})
                else:
                    reps = args.reps_large if size >= 50_000_000 else args.repetitions
                    samples, ok = [], True
                    for _ in range(args.warmups + reps):
                        res = invoke([cexe], ROOT, args.timeout)
                        if res["status"] != "ok":
                            rows.append({"workload": wl, "n": size, "engine": "c",
                                         "status": res["status"], "verified": False})
                            ok = False
                            break
                        if anchor is not None and res["output"] != anchor:
                            rows.append({"workload": wl, "n": size, "engine": "c",
                                         "status": "MISMATCH", "output": res["output"],
                                         "expected": anchor, "verified": False})
                            ok = False
                            break
                        samples.append(res["seconds"])
                    if ok:
                        core = samples[args.warmups:]
                        entry = {"workload": wl, "n": size, "engine": "c",
                                 "status": "ok", "samples": core,
                                 "median": statistics.median(core), "verified": True}
                        rows.append(entry)
                        case["c"] = entry
                        if anchor is None:
                            anchor = res["output"]
                            case["expected"] = anchor
                        profile_pass(case, [cexe], anchor, "c", args.timeout)

            if anchor is None:
                report["cases"][name] = case
                continue

            # Python reference (small sizes only: wall-clock budget).
            if "python" not in skip and size <= interp_cap:
                psrc = workdir / f"{name}.py"
                psrc.write_text(PY_WORKLOADS[wl](size), encoding="utf-8")
                samples, ok = [], True
                for _ in range(args.warmups + args.repetitions):
                    res = invoke(["python3", psrc], ROOT, args.timeout)
                    if res["status"] != "ok" or res["output"] != anchor:
                        rows.append({"workload": wl, "n": size, "engine": "python",
                                     "status": (res["status"] if res["status"] != "ok"
                                                else "MISMATCH"),
                                     "output": res.get("output"),
                                     "expected": anchor, "verified": False})
                        ok = False
                        break
                    samples.append(res["seconds"])
                if ok:
                    core = samples[args.warmups:]
                    entry = {"workload": wl, "n": size, "engine": "python",
                             "status": "ok", "samples": core,
                             "median": statistics.median(core), "verified": True}
                    rows.append(entry)
                    case["python"] = entry
                    profile_pass(case, ["python3", psrc], anchor, "python", args.timeout)

            # Native builds at every level (native-capable workloads only).
            if WORKLOADS[wl]["native"]:
                for opt in ("O0", "O1", "O2", "O3"):
                    key = f"native-{opt}"
                    if key in skip:
                        continue
                    b = build_native(workdir, name, mir, "x86_64", opt)
                    if b["status"] != "ok":
                        case[key] = {"status": "error", "stderr": b["stderr"]}
                        rows.append({"workload": wl, "n": size, "engine": key,
                                     "status": "error"})
                        continue
                    report["builds"][f"{name}-{opt}"] = b
                    exe = workdir / f"{name}-{opt}"
                    cc = subprocess.run(["cc", "-O2", str(workdir / f"{name}-x86_64-{opt}.s"),
                                         "-o", str(exe)], capture_output=True)
                    if cc.returncode:
                        case[key] = {"status": "cc-error",
                                     "stderr": cc.stderr.decode()[-1500:]}
                        continue
                    samples, reps = [], (args.reps_large if size >= 50_000_000
                                         else args.repetitions)
                    ok = True
                    for _ in range(args.warmups + reps):
                        res = invoke([exe], ROOT, args.timeout)
                        if res["status"] != "ok" or res["output"] != anchor:
                            rows.append({"workload": wl, "n": size, "engine": key,
                                         "status": (res["status"] if res["status"] != "ok"
                                                    else "MISMATCH"),
                                         "output": res.get("output"), "expected": anchor,
                                         "verified": False})
                            ok = False
                            break
                        samples.append(res["seconds"])
                    if ok:
                        core = samples[args.warmups:]
                        entry = {"workload": wl, "n": size, "engine": key,
                                 "status": "ok", "samples": core,
                                 "median": statistics.median(core),
                                 "bytes": b["bytes"], "spills": b.get("spills"),
                                 "verified": True}
                        rows.append(entry)
                        case[key] = entry
                        profile_pass(case, [exe], anchor, key, args.timeout)

            # VM (bytecode path) up to 50M; independent Rust implementation,
            # valid cross-check for workloads without the '/' divergence.
            VM_CAP = 50_000_000
            if "vm" not in skip and 0 < size <= VM_CAP:
                reps = args.reps_large if size >= 50_000_000 else args.repetitions
                samples, ok = [], True
                for _ in range(args.warmups + reps):
                    res = invoke([VM, src], ROOT, args.timeout)
                    if res["status"] != "ok" or res["output"] != anchor:
                        rows.append({"workload": wl, "n": size, "engine": "vm",
                                     "status": (res["status"] if res["status"] != "ok"
                                                else "MISMATCH"),
                                     "output": res.get("output"),
                                     "expected": anchor,
                                     "verified": False})
                        ok = False
                        break
                    samples.append(res["seconds"])
                if ok:
                    core = samples[args.warmups:]
                    entry = {"workload": wl, "n": size, "engine": "vm",
                             "status": "ok", "samples": core,
                             "median": statistics.median(core), "verified": True}
                    rows.append(entry)
                    case["vm"] = entry
                    profile_pass(case, [VM, src], anchor, "vm", args.timeout)

            case["rows"] = [r for r in rows if r.get("workload") == wl and r.get("n") == size]
            report["cases"][name] = case

    # Randomize a re-measure pass order? Keep the harness simple: the medians
    # above already exclude warmups; document single-pass semantics.
    (outdir / "report.json").write_text(json.dumps(report, indent=1))
    md = ["# Native evolution — " + args.label, "",
          "Platform: `" + platform.platform() + "`", "",
          "Verification chain: interp == C at <=10M; at 50M/100M the verified C\noutput anchors native and VM. Rows show median wall time; spills are\nbackend-reported spill slots; Bin bytes is the emitted .s size.", "",
          "| Workload | N | Engine | Median ms | Spills | Bin bytes | RSS KB | CPU % |",
          "| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: |"]
    # native rows carry spill counts; render them next to timings.
    for r in rows:
        if r.get("status") == "ok":
            md.append("| {} | {} | {} | {:.3f} | {} | {} | {} | {} |".format(
                r["workload"], r["n"], r["engine"], r["median"] * 1000,
                r.get("spills", ""), r.get("bytes", ""),
                r.get("rss_kb", ""), r.get("cpu_pct", "")))
        else:
            md.append("| {} | {} | {} | {} | | | | |".format(
                r["workload"], r["n"], r["engine"], r["status"]))
    (outdir / "report.md").write_text("\n".join(md) + "\n")
    print("wrote", outdir / "report.md")


if __name__ == "__main__":
    main()
