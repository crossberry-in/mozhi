#!/usr/bin/env python3
"""Mz Universal Backend — differential test runner (spec section 10).

Pipeline under test:
    .mz source -> Rust toolchain (mz export) -> Mozhi-written backend
    (native/main.mz) -> GNU assembly -> cc/zig cc -> executable
    compared against the Rust engine's observable behavior.

Matrix: programs x targets (x86_64 native; arm64/riscv64 when a cross
assembler + emulator are available) x optimization levels (O0-O3).

Every mismatch fails the suite; successful compilation alone is never
treated as proof of correctness.

Usage: python3 tests/native_mz_backend_test.py
Environment:
    MOZHI_BIN          interpreter binary (default interpreter/build/mozhi)
    MOZHI_311_BIN      Rust mz binary (default target/debug/mz)
    MOZHI_ZIG          zig binary for arm64/riscv64 assembly (optional)
    MOZHI_QEMU_AARCH64 qemu-aarch64 for arm64 execution (optional)
    MOZHI_QEMU_RISCV64 qemu-riscv64 for riscv64 execution (optional)
"""
import os
import platform
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INTERP = Path(os.environ.get("MOZHI_BIN", ROOT / "interpreter/build/mozhi"))
MZ = Path(os.environ.get("MOZHI_311_BIN", ROOT / "target/debug/mz"))
ZIG = os.environ.get("MOZHI_ZIG", "/tmp/zig/zig")
QEMU_A64 = os.environ.get("MOZHI_QEMU_AARCH64", "/tmp/qemu-extract/usr/bin/qemu-aarch64")
QEMU_RV64 = os.environ.get("MOZHI_QEMU_RISCV64", "/tmp/qemu-extract/usr/bin/qemu-riscv64")
MAIN_MZ = ROOT / "native/main.mz"

PROGRAMS = {
    "fib": """fn fibonacci(n) {
    if n < 2 { return n }
    return fibonacci(n - 1) + fibonacci(n - 2)
}
echo(fibonacci(20))
""",
    "sum": """let s = 0
let i = 1
while i <= 100 {
    s = s + i
    i = i + 1
}
echo(s)
""",
    "arith": """fn calc(a, b, c) {
    return a * b + c / 2 - b % 3
}
echo(7 / 2)
echo(-7 / 2)
echo(-7 % 2)
echo(calc(10, 4, 9))
echo(0 - 3)
echo(2 * 3 + 4)
""",
    "strings": """echo("hello from the mozhi backend")
echo(true)
echo(false)
echo(1 < 2)
echo(2 == 2)
echo("தமிழ்")
""",
    "multi": """fn add3(a, b, c) {
    return a + b + c
}
fn twice(n) {
    return n * 2
}
echo(add3(twice(3), 4, add3(1, 1, 1)))
""",
}

TARGETS = {
    "x86_64": {"cc": "cc", "qemu": None},
    "arm64": {"cc": "aarch64", "qemu": QEMU_A64},
    "riscv64": {"cc": "riscv64", "qemu": QEMU_RV64},
}

OPT_LEVELS = ["O0", "O1", "O2", "O3"]


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, timeout=kw.pop("timeout", 120), **kw)


def reference(workdir, name, source):
    """Rust toolchain: compile once, run through the engine, keep stdout."""
    src = workdir / f"{name}.mz"
    src.write_text(source, encoding="utf-8")
    r = run([str(MZ), "export", str(src), "-o", str(workdir / f"{name}.mir.json")])
    if r.returncode != 0:
        raise RuntimeError(f"export failed for {name}: {r.stderr.decode()}")
    r = run([str(MZ), "run", str(workdir / f"{name}.mir.json")])
    return r.returncode, r.stdout, r.stderr


def build_backend(workdir, name, target, opt):
    """Run the Mozhi-written backend; returns the .s path."""
    out_s = workdir / f"{name}-{target}-{opt}.s"
    r = run([
        str(INTERP), str(MAIN_MZ), "build",
        str(workdir / f"{name}.mir.json"),
        "--cwd", str(workdir),
        "--target", target, "--opt", opt,
        "--out", str(out_s),
    ], cwd=str(ROOT / "native"), timeout=300)
    if r.returncode != 0:
        raise RuntimeError(f"backend failed ({target}/{opt}): {r.stdout.decode()}{r.stderr.decode()}")
    return out_s


def assemble(out_s, target, exe):
    if target == "x86_64":
        if platform.machine().lower() not in ("x86_64", "amd64"):
            # The host assembler cannot process x86_64 mnemonics (e.g. running
            # on ubuntu-24.04-arm). Assembly is cross-verified on x86_64 hosts.
            return False
        cmd = ["cc", "-O2", str(out_s), "-o", str(exe)]
    else:
        zig = Path(ZIG)
        if not zig.exists():
            return False
        triple = "aarch64-linux-musl" if target == "arm64" else "riscv64-linux-musl"
        cmd = [str(zig), "cc", "-target", triple, "-O2", str(out_s), "-o", str(exe)]
    r = run(cmd, timeout=300)
    if r.returncode != 0:
        raise RuntimeError(f"assemble failed ({target}): {r.stderr.decode()[:400]}")
    return True


def execute(exe, target):
    qemu = TARGETS[target]["qemu"]
    if target != "x86_64":
        if qemu and Path(qemu).exists():
            return run([qemu, str(exe)], timeout=120)
        return None  # emulator unavailable: skip execution, assembly still verified
    return run([str(exe)], timeout=60)


class BackendDifferential:
    def __init__(self):
        self.passed = 0
        self.failed = 0
        self.skipped = 0
        self.failures = []

    def report(self, ok, label, detail=""):
        if ok:
            self.passed += 1
        else:
            self.failed += 1
            self.failures.append(f"{label}: {detail}")
            print(f"  FAIL {label}: {detail}")

    def run_matrix(self, workdir):
        for name, source in PROGRAMS.items():
            rc, out, err = reference(workdir, name, source)
            self.report(rc == 0, f"reference/{name}", f"rust engine exit {rc}: {err.decode()[:200]}")
            for target in TARGETS:
                for opt in OPT_LEVELS:
                    label = f"{name}/{target}/{opt}"
                    try:
                        out_s = build_backend(workdir, name, target, opt)
                        exe = workdir / f"{name}-{target}-{opt}.bin"
                        have_cc = assemble(out_s, target, exe)
                        if not have_cc:
                            self.skipped += 1
                            print(f"  SKIP {label} (no assembler for this host/target pair)")
                            continue
                        r = execute(exe, target)
                        if r is None:
                            # Assembly produced and linked: encoding verified,
                            # execution requires the target environment.
                            self.skipped += 1
                            print(f"  SKIP {label} (no emulator; assembly verified)")
                            continue
                        self.report(
                            r.returncode == rc and r.stdout == out,
                            label,
                            f"exit {r.returncode} vs {rc}; stdout {r.stdout[:80]!r} vs {out[:80]!r}",
                        )
                    except Exception as e:  # noqa: BLE001 — report every failure
                        self.report(False, label, str(e)[:300])

    def run_negative_tests(self, workdir):
        """Invalid MIR must be refused, never miscompiled (spec section 10)."""
        cases = {
            "uninitialized": '{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number","Number"],"blocks":[{"instructions":[{"op":"copy","dst":1,"src":0}],"term":{"op":"return","slot":0}}]}]}',
            "bad_edge": '{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number"],"blocks":[{"instructions":[{"op":"const","dst":0,"value":{"int":1}}],"term":{"op":"jump","block":9}}]}]}',
            "wrong_version": '{"format":"mozhi-mir-interchange","version":99,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number"],"blocks":[{"instructions":[{"op":"const","dst":0,"value":{"int":1}}],"term":{"op":"return","slot":0}}]}]}',
            "bad_json": '{"format": broken',
        }
        for label, text in cases.items():
            doc = workdir / f"bad-{label}.mir.json"
            doc.write_text(text)
            r = run([
                str(INTERP), str(MAIN_MZ), "build", str(doc),
                "--cwd", str(workdir), "--target", "x86_64", "--opt", "O0",
                "--out", str(workdir / "bad.s"),
            ], cwd=str(ROOT / "native"))
            self.report(r.returncode != 0, f"negative/{label}", "backend accepted invalid input")

    def run_verify_cli(self, workdir):
        doc = workdir / "ok.mir.json"
        doc.write_text('{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number"],"blocks":[{"instructions":[{"op":"const","dst":0,"value":{"int":42}}],"term":{"op":"return","slot":0}}]}]}')
        r = run([str(INTERP), str(MAIN_MZ), "verify", str(doc), "--cwd", str(workdir)],
                cwd=str(ROOT / "native"))
        self.report(r.returncode == 0 and b"verified" in r.stdout, "verify/ok", r.stdout.decode()[:120])

    def run_backend_selftest(self):
        """In-process structural checks shipped with the backend itself:
        peephole idempotency, build determinism, verifier refusal."""
        r = run([str(INTERP), str(MAIN_MZ), "selftest"], cwd=str(ROOT / "native"))
        self.report(r.returncode == 0 and b"0 failed" in r.stdout,
                    "backend/selftest", r.stdout.decode()[-200:])

    def run_determinism(self, workdir):
        """Same interchange built twice must produce byte-identical assembly
        at every level (spec section 5: deterministic and idempotent)."""
        name = "fib"
        src = workdir / f"{name}.mz"
        src.write_text(PROGRAMS[name], encoding="utf-8")
        mir = workdir / f"{name}.mir.json"
        r = run([str(MZ), "export", str(src), "-o", str(mir)])
        if r.returncode != 0:
            self.report(False, "determinism/export", r.stderr.decode()[:200])
            return
        for target in TARGETS:
            for opt in OPT_LEVELS:
                outs = []
                for rep in (1, 2):
                    s = workdir / f"{name}-{target}-{opt}-r{rep}.s"
                    try:
                        rr = run([
                            str(INTERP), str(MAIN_MZ), "build", str(mir),
                            "--cwd", str(workdir),
                            "--target", target, "--opt", opt,
                            "--out", str(s.name),
                        ], cwd=str(ROOT / "native"), timeout=300)
                        if rr.returncode != 0:
                            raise RuntimeError(rr.stdout.decode() + rr.stderr.decode())
                        outs.append(s.read_bytes())
                    except Exception as e:  # noqa: BLE001
                        self.report(False, f"determinism/{target}/{opt}", str(e)[:200])
                        outs = None
                        break
                if outs:
                    self.report(outs[0] == outs[1], f"determinism/{target}/{opt}",
                                "assembly differs between identical builds")


def main():
    if not INTERP.exists():
        print(f"interpreter not found: {INTERP} (build: make -C interpreter)")
        return 2
    if not MZ.exists():
        print(f"rust mz not found: {MZ} (build: cargo build -p mozhi)")
        return 2
    with tempfile.TemporaryDirectory(prefix="mzbackend") as td:
        workdir = Path(td)
        t = BackendDifferential()
        t.run_matrix(workdir)
        t.run_negative_tests(workdir)
        t.run_verify_cli(workdir)
        t.run_backend_selftest()
        t.run_determinism(workdir)
        print(f"\nnative backend differential: {t.passed} passed, {t.failed} failed, {t.skipped} skipped (assembly-only)")
        for f in t.failures:
            print(f"  - {f}")
        return 1 if t.failed else 0


if __name__ == "__main__":
    sys.exit(main())
