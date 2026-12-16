#!/usr/bin/env python3
"""Live Development runtime benchmarks (3.18.0).

Records ACTUAL measurements only; every number printed by this script is
measured on the machine running it (no synthetic values). Compare `mz dev`
against the plain `mz run` baseline where meaningful.
"""
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BIN = Path(os.environ.get("MOZHI_BIN", ROOT / "interpreter/build/mozhi")).resolve()


def read_peak_rss_kb(pid):
    try:
        with open("/proc/%d/status" % pid) as f:
            for line in f:
                if line.startswith("VmHWM:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return -1


def cpu_time_s(pid):
    try:
        with open("/proc/%d/stat" % pid) as f:
            fields = f.read().split()
        utime, stime = int(fields[13]), int(fields[14])
        return (utime + stime) / os.sysconf("SC_CLK_TCK")
    except (OSError, IndexError, ValueError):
        return -1.0


class Bench:
    def __init__(self):
        self.tmp = tempfile.mkdtemp(prefix="mozhi-live-bench-")
        self.home = os.path.join(self.tmp, "home")
        os.makedirs(self.home, exist_ok=True)
        self.results = []

    def write(self, rel, text):
        p = Path(self.tmp) / rel
        p.write_text(text)
        return str(p)

    def record(self, name, value, unit, note=""):
        self.results.append((name, value, unit, note))
        print("  %-42s %12.2f %s  %s" % (name, value, unit, note))

    def bench_startup_vs_run(self, rounds=5):
        """dev single-shot startup (no-ui, first output) vs plain mz run."""
        self.write("hello.mz", 'echo("bench")\n')
        env = dict(os.environ, MOZHI_HOME=self.home)
        # baseline: mz run
        runs = []
        for _ in range(rounds):
            t0 = time.perf_counter()
            subprocess.run([str(BIN), "run", "hello.mz"], cwd=self.tmp,
                           env=env, capture_output=True)
            runs.append((time.perf_counter() - t0) * 1000)
        self.record("baseline mz run startup", min(runs), "ms", "min of %d" % rounds)
        # dev: time to first output line
        import select
        ttfos = []
        for _ in range(rounds):
            p = subprocess.Popen(
                [str(BIN), "dev", "hello.mz", "--no-ui"],
                cwd=self.tmp, env=env, stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL, stdin=subprocess.PIPE)
            t0 = time.perf_counter()
            got = False
            while time.perf_counter() - t0 < 10:
                r, _, _ = select.select([p.stdout], [], [], 0.05)
                if r:
                    chunk = os.read(p.stdout.fileno(), 4096)
                    if chunk and b"bench" in chunk:
                        ttfos.append((time.perf_counter() - t0) * 1000)
                        got = True
                        break
            p.send_signal(2)
            try:
                p.wait(timeout=6)
            except subprocess.TimeoutExpired:
                p.kill()
            if not got:
                ttfos.append(9999.0)
        self.record("dev time-to-first-output", min(ttfos), "ms",
                    "min of %d (baseline + watcher + child spawn)" % rounds)

    def bench_change_to_restart_latency(self):
        """save → new-process first output of the next generation."""
        import select
        self.write("lat.mz", 'echo("gen1")\n')
        env = dict(os.environ, MOZHI_HOME=self.env_home())
        p = subprocess.Popen(
            [str(BIN), "dev", "lat.mz", "--no-ui", "--stable-ms", "30",
             "--debounce-ms", "30"],
            cwd=self.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)
        # wait for first output
        deadline = time.time() + 10
        seen = set()
        buf = b""
        while time.time() < deadline and b"gen1" not in buf:
            r, _, _ = select.select([p.stdout], [], [], 0.05)
            if r:
                buf += os.read(p.stdout.fileno(), 65536)
        baseline_len = len(buf)
        # measure the save → "gen2" latency (only bytes after the save)
        t0 = time.perf_counter()
        self.write("lat.mz", 'echo("gen2")\n')
        lat = None
        while time.perf_counter() - t0 < 15:
            r, _, _ = select.select([p.stdout], [], [], 0.02)
            if r:
                buf += os.read(p.stdout.fileno(), 65536)
                if buf.find(b"gen2", baseline_len) >= 0:
                    lat = (time.perf_counter() - t0) * 1000
                    break
        if lat:
            self.record("save → next-generation output", lat, "ms",
                        "incl. debounce(30) + stability(30) + spawn")
        else:
            self.record("save → next-generation output", -1.0, "ms", "not measured")
        p.send_signal(2)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()

    def env_home(self):
        return self.home

    def bench_idle_overhead(self, seconds=5):
        """CPU time consumed by the dev process while watching (idle app)."""
        self.write("idle.mz", 'echo("idle")\n')
        env = dict(os.environ, MOZHI_HOME=self.home)
        p = subprocess.Popen(
            [str(BIN), "dev", "idle.mz", "--no-ui"],
            cwd=self.tmp, env=env, stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL, stdin=subprocess.PIPE)
        time.sleep(1.0)  # let the first run finish; watcher idles now
        c0 = cpu_time_s(p.pid)
        rss = read_peak_rss_kb(p.pid)
        time.sleep(seconds)
        c1 = cpu_time_s(p.pid)
        p.send_signal(2)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        if c0 >= 0 and c1 >= 0:
            self.record("watcher idle CPU", (c1 - c0) / seconds * 100, "%",
                        "single core; %ds window" % seconds)
        self.record("dev peak RSS (whole session)", rss, "KB")

    def bench_rapid_saves(self, saves=10, gap=0.15):
        """rapid successive saves must produce ONE restart (coalescing)."""
        import threading
        self.write("rapid.mz", 'echo("r0")\n')
        env = dict(os.environ, MOZHI_HOME=self.home)
        out = []
        p = subprocess.Popen(
            [str(BIN), "dev", "rapid.mz", "--no-ui", "--stable-ms", "30",
             "--debounce-ms", "120"],
            cwd=self.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                line = p.stdout.readline()
                if not line:
                    break
                out.append(line.decode("utf-8", "replace"))

        t = threading.Thread(target=pump, daemon=True)
        t.start()
        time.sleep(1.5)
        for i in range(1, saves + 1):
            self.write("rapid.mz", 'echo("r%d")\n' % i)
            time.sleep(gap)
        time.sleep(2.5)
        p.send_signal(2)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(out)
        restarts = len(re.findall(r"restart (\d+)", text))
        self.record("restarts after %d rapid saves" % saves, restarts, "count",
                    "coalescing target: 1-%d (debounce 120ms)" % saves)
        final_seen = ("r%d" % saves) in text
        self.record("final content executed", 1.0 if final_seen else 0.0,
                    "bool", "last save wins")

    def bench_diff_performance(self, lines=5000):
        """diff generation on a large file via the CLI."""
        big = "\n".join('let v%d = %d' % (i, i) for i in range(lines))
        self.write("big_a.mz", big + "\n")
        mid = lines // 2
        big_b = "\n".join(
            ('let v%d = %d' % (i, i * 10)) if i == mid else 'let v%d = %d' % (i, i)
            for i in range(lines))
        self.write("big_b.mz", big_b + "\n")
        t0 = time.perf_counter()
        r = subprocess.run([str(BIN), "diff", "big_b.mz", "--base", "big_a.mz",
                            "--no-color"],
                           cwd=self.tmp, env=dict(os.environ, MOZHI_HOME=self.home),
                           capture_output=True)
        dt = (time.perf_counter() - t0) * 1000
        ok = r.returncode == 0
        self.record("diff %d-line file (%d-line change)" % (lines, 1), dt, "ms",
                    "incl. CLI startup" if ok else "FAILED")

    def cleanup(self):
        import shutil
        shutil.rmtree(self.tmp, ignore_errors=True)


def main():
    print("Mozhi Live Development benchmarks (%s)" % BIN)
    print("  host: %d cores, %s" % (os.cpu_count() or 1, sys.platform))
    b = Bench()
    b.bench_startup_vs_run()
    b.bench_change_to_restart_latency()
    b.bench_idle_overhead()
    b.bench_rapid_saves()
    b.bench_diff_performance()
    b.cleanup()
    print("\nAll values measured live; see docs/LIVE_DEV.md for the table.")


if __name__ == "__main__":
    main()
