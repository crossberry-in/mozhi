#!/usr/bin/env python3
"""Differential, property and boundary tests for the Mozhi-written native
backend evolution (tests/native_evolution_test.py).

Pipeline under test:
    .mz source --(selfhost mzc export)--> MIR interchange
      --(native/main.mz build --opt O0..O3)--> GNU assembly
      --(cc)--> executable
compared against the C++ interpreter running the same .mz source.

Sections:
  1. Randomized property tests — seeded random integer-subset programs
     (loops, arithmetic, comparisons, calls, nested loops); every program
     must produce byte-identical stdout under the interpreter and the
     backend at O0/O1/O2/O3.
  2. Boundary tests — 2^31 / 2^32 / 2^53-1 / 2^53+1 / negatives through
     arithmetic, memory and printing (the shapes that broke before the
     exact-constant work).
  3. Nested loops and recursion — shapes the loop optimizer must skip or
     transform exactly.
  4. Verifier refusal — malformed MIR documents are refused with a
     diagnostic and NO artifact is written (fail-closed check).
  5. Determinism — two builds of the same input at the same level produce
     byte-identical assembly.
  6. ARM64 constant expansion — for known constants the movz/movk lanes
     must match the exact 16-bit decomposition (assembler unavailable in
     this environment; the text is checked instead).

Usage: python3 tests/native_evolution_test.py
Environment:
    MOZHI_BIN   interpreter binary (default interpreter/build/mozhi)
"""
import json
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INTERP = Path(os.environ.get("MOZHI_BIN", ROOT / "interpreter/build/mozhi"))
SELFHOST = ROOT / "selfhost/frontend"
NATIVE = ROOT / "native"
MAIN_MZ = NATIVE / "main.mz"
WORK = ROOT / "native/work/evolution-tests"

random.seed(20261226)
failures = []
passed = 0


def run(cmd, cwd, timeout=240):
    return subprocess.run([str(c) for c in cmd], cwd=str(cwd),
                          capture_output=True, timeout=timeout)


def interp_output(src):
    r = run([INTERP, src], ROOT)
    if r.returncode:
        return None, (r.stdout + r.stderr).decode(errors="replace")[-300:]
    return r.stdout.decode(errors="strict"), ""


def export_mir(src, mir):
    r = run([INTERP, "mzc.mz", "export", str(src), "-o", str(mir)], SELFHOST)
    if r.returncode:
        raise RuntimeError("mzc export failed: " + (r.stdout + r.stderr).decode()[-300:])


def build(mir, opt, out_s, target="x86_64"):
    r = run([INTERP, MAIN_MZ, "build", str(mir), "--target", target,
             "--opt", opt, "--out", str(out_s)], NATIVE)
    if r.returncode:
        return False, (r.stdout + r.stderr).decode(errors="replace")[-300:]
    return True, r.stdout.decode()


def assemble_and_run(out_s, name):
    exe = out_s.with_suffix("")
    cc = run(["cc", "-O2", out_s, "-o", exe], NATIVE)
    if cc.returncode:
        return None, "cc failed: " + cc.stderr.decode()[-200:]
    r = run([exe], NATIVE)
    if r.returncode:
        return None, "runtime failure (signal %d)" % (r.returncode - 128)
    return r.stdout.decode(errors="strict"), ""


def check(label, ok, detail=""):
    global passed
    if ok:
        passed += 1
        print("  ok   " + label)
    else:
        failures.append(label + (" — " + detail if detail else ""))
        print("  FAIL " + label + (" — " + detail if detail else ""))


# --- program generators -------------------------------------------------------

def gen_program(rng):
    """Random integer-subset program; returns (name, source)."""
    lines = []
    acc = rng.choice("suvwx")
    lines.append(f"let {acc} = {rng.randint(-50, 50)}")
    nloops = rng.randint(1, 3)
    for L in range(nloops):
        ivar = f"i{L}"
        bound = rng.randint(1, 30)
        step = rng.choice([1, 1, 1, 2])
        lines.append(f"let {ivar} = {rng.randint(0, 4)}")
        lines.append(f"while {ivar} < {bound} {{")
        body_ops = rng.randint(1, 4)
        for _ in range(body_ops):
            kind = rng.choice(["add", "sub", "mul", "mod", "cond"])
            if kind == "add":
                lines.append(f"    {acc} = {acc} + {ivar} * {rng.randint(1, 9)} + {rng.randint(-20, 20)}")
            elif kind == "sub":
                lines.append(f"    {acc} = {acc} - {ivar} % {rng.randint(2, 11)}")
            elif kind == "mul":
                lines.append(f"    {acc} = {acc} * 2 + {ivar} / 2 * 2")
            elif kind == "mod":
                lines.append(f"    if {ivar} % {rng.randint(2, 7)} == 0 {{")
                lines.append(f"        {acc} = {acc} + {rng.randint(1, 30)}")
                lines.append("    }")
            else:
                lines.append(f"    if {ivar} > {rng.randint(1, 20)} {{")
                lines.append(f"        {acc} = {acc} - 1")
                lines.append("    }")
        lines.append(f"    {ivar} = {ivar} + {step}")
        lines.append("}")
    lines.append(f"echo({acc})")
    return "rand", "\n".join(lines) + "\n"


def boundary_program():
    # Only the scalar MIR integer subset: no runtime builtins here (floor,
    # int(), string() are not lowered to MIR — those paths were verified
    # directly against the interpreter during the constant work).
    return """echo(2147483647)
echo(2147483648)
echo(4294967295)
echo(4294967296)
echo(-4294967296)
echo(9007199254740991)
echo(9007199254740993)
echo(-9007199254740991)
let x = 4294967296
let i = 0
while i < 3 {
    x = (x * 1664525 + 1013904223) % 4294967296
    i = i + 1
}
echo(x)
let y = 0 - 2147483648
echo(y % 7)
echo(y / 4096)
echo(y + 1)
echo(0 - y)
echo(2147483647 + 1)
echo(2147483648 * 2)
"""


def nested_program():
    return """let total = 0
let i = 0
while i < 6 {
    let j = 0
    while j < 5 {
        let k = 0
        while k < 4 {
            total = total + i * j + k % 3
            k = k + 1
        }
        j = j + 1
    }
    i = i + 1
}
echo(total)
fn fib(n) {
    if n < 2 { return n }
    return fib(n - 1) + fib(n - 2)
}
echo(fib(16))
fn sumdown(n) {
    if n <= 0 { return 0 }
    return n + sumdown(n - 1)
}
echo(sumdown(50))
"""


def main():
    print("== native evolution differential tests ==")
    if not INTERP.exists():
        print("interpreter missing: " + str(INTERP))
        return 1
    WORK.mkdir(parents=True, exist_ok=True)

    # 1. randomized property tests
    print("-- randomized property tests (25 programs x O0-O3)")
    for t in range(25):
        name, src = gen_program(random)
        srcp = WORK / f"rand{t}.mz"
        srcp.write_text(src, encoding="utf-8")
        expected, err = interp_output(srcp)
        if expected is None:
            check(f"rand{t} interpreter", False, err)
            continue
        mir = WORK / f"rand{t}.mir.json"
        export_mir(srcp, mir)
        ok_all = True
        detail = ""
        for opt in ("O0", "O1", "O2", "O3"):
            out_s = WORK / f"rand{t}-{opt}.s"
            ok, berr = build(mir, opt, out_s)
            if not ok:
                ok_all, detail = False, f"{opt}: build failed: {berr}"
                break
            got, rerr = assemble_and_run(out_s, f"rand{t}-{opt}")
            if got is None:
                ok_all, detail = False, f"{opt}: {rerr}"
                break
            if got != expected:
                ok_all, detail = False, (f"{opt}: got {got.strip()!r} "
                                         f"expected {expected.strip()!r}")
                break
        check(f"rand{t}", ok_all, detail)

    # 2. boundary tests
    print("-- integer boundary tests")
    srcp = WORK / "boundary.mz"
    srcp.write_text(boundary_program(), encoding="utf-8")
    expected, err = interp_output(srcp)
    mir = WORK / "boundary.mir.json"
    export_mir(srcp, mir)
    ok_all, detail = True, ""
    for opt in ("O0", "O1", "O2", "O3"):
        out_s = WORK / f"boundary-{opt}.s"
        ok, berr = build(mir, opt, out_s)
        if not ok:
            ok_all, detail = False, f"{opt}: {berr}"
            break
        got, rerr = assemble_and_run(out_s, f"boundary-{opt}")
        if got is None or got != expected:
            ok_all, detail = False, f"{opt}: got {got!r} expected {expected!r} {rerr}"
            break
    check("boundaries O0-O3", ok_all, detail)

    # 3. nested loops and recursion
    print("-- nested loops and recursion")
    srcp = WORK / "nested.mz"
    srcp.write_text(nested_program(), encoding="utf-8")
    expected, err = interp_output(srcp)
    mir = WORK / "nested.mir.json"
    export_mir(srcp, mir)
    ok_all, detail = True, ""
    for opt in ("O0", "O1", "O2", "O3"):
        out_s = WORK / f"nested-{opt}.s"
        ok, berr = build(mir, opt, out_s)
        if not ok:
            ok_all, detail = False, f"{opt}: {berr}"
            break
        got, rerr = assemble_and_run(out_s, f"nested-{opt}")
        if got is None or got != expected:
            ok_all, detail = False, f"{opt}: got {got!r} expected {expected!r}"
            break
    check("nested+recursion O0-O3", ok_all, detail)

    # 4. verifier refusal: malformed interchange must be refused, no artifact
    print("-- verifier refusal (fail-closed)")
    bad = WORK / "bad.mir.json"
    bad.write_text('{"format":"mozhi-mir-interchange","version":1,"entry":0,'
                   '"strings":[],"functions":[{"name":"","params":0,'
                   '"slots":[],"blocks":[]}]}', encoding="utf-8")
    out_s = WORK / "bad.s"
    if out_s.exists():
        out_s.unlink()
    ok, out = build(bad, "O2", out_s)
    check("malformed MIR refused", not ok and not out_s.exists(),
          "backend accepted malformed input or wrote an artifact")

    # inexact int constant must be refused (NAT005)
    bad2 = WORK / "bad2.mir.json"
    doc = json.loads((WORK / "boundary.mir.json").read_text())
    found = False
    for f in doc["functions"]:
        for b in f["blocks"]:
            for inst in b["instructions"]:
                if inst["op"] == "const" and "int" in inst.get("value", {}):
                    inst["value"] = {"int": 1e30}
                    found = True
                    break
    bad2.write_text(json.dumps(doc))
    out_s2 = WORK / "bad2.s"
    if out_s2.exists():
        out_s2.unlink()
    ok, out = build(bad2, "O1", out_s2)
    check("inexact int const refused (NAT005)",
          not ok and not out_s2.exists() and "NAT005" in out, out[-120:])

    # 5. determinism: two builds -> identical bytes
    print("-- build determinism")
    mir = WORK / "boundary.mir.json"
    s1 = WORK / "det1.s"
    s2 = WORK / "det2.s"
    build(mir, "O3", s1)
    build(mir, "O3", s2)
    check("O3 deterministic", s1.read_bytes() == s2.read_bytes())

    # 6. ARM64 constant expansion lanes
    print("-- arm64 constant expansion")
    arm_s = WORK / "boundary-arm64.s"
    ok, out = build(mir, "O2", arm_s, target="arm64")
    text = arm_s.read_text() if ok else ""
    # 2147483648 = 2^31 -> movz lane 2 = 0x8000, lsl 48? 0x80000000:
    # lanes [0, 0, 32768, 0] -> movz w/x reg, #32768, lsl #16
    check("arm64 built", ok, out[-150:])
    check("arm64 lane 2^31", "movz" in text and "#32768, lsl #16" in text, "")
    # 9007199254740993 = 0x20000000000001 -> lane3=32 (lsl 48), lane0=1
    check("arm64 lane 2^53+1", "#32, lsl #48" in text and "movk" in text
          and "#1" in text, "")

    print("")
    print(f"passed: {passed}  failed: {len(failures)}")
    for f in failures:
        print("  FAIL: " + f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
