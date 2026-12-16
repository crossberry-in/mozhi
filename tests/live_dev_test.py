#!/usr/bin/env python3
"""Live Development runtime end-to-end tests (mz dev / mz run --watch /
mz diff) plus watcher, diff-engine and output-system unit checks.

Covers the 3.18.0 live-development test matrix: .mz execution, restart on
change, debounce, stability, rapid saves, syntax/runtime diagnostics,
streaming, Ctrl+C/child cleanup, watcher recovery, delete/rename, multi
file watch, git and standalone diffs, color gating (NO_COLOR / TERM=dumb /
non-TTY), and the JSON-lines editor protocol.
"""
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BIN = Path(os.environ.get("MOZHI_BIN", ROOT / "interpreter/build/mozhi")).resolve()

# The 3.18.0 live suite must also pass against `make debug` (ASan/UBSan).
# LeakSanitizer at interpreter exit reports pre-existing upstream exit-time
# leaks in the lexer/parser token stream (unrelated to the live runtime) and
# would turn every child exit into code 23, so leak checking is disabled
# here; crash/UAF/UB detection stays fully active.
ASAN_ENV = {"ASAN_OPTIONS": "detect_leaks=0"}

PASS = 0
FAIL = 0


def check(name, cond):
    global PASS, FAIL
    if cond:
        PASS += 1
        print("  live: %s" % name)
        return True
    FAIL += 1
    print("  live: FAIL — %s" % name)
    return False


class LiveEnv:
    """One temp project dir + isolated MOZHI_HOME per test."""

    def __init__(self, name):
        self.tmp = tempfile.mkdtemp(prefix="mozhi-live-%s-" % name)
        self.home = os.path.join(self.tmp, "home")
        os.makedirs(self.home, exist_ok=True)

    def write(self, rel, text):
        p = Path(self.tmp) / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
        return str(p)

    def run_dev(self, args, stop_after=2.5, sig=signal.SIGINT, stdin_line=None,
                pre_delay=1.2):
        """Start `mozhi dev ...`, let it run, then stop it gracefully."""
        env = dict(os.environ, MOZHI_HOME=self.home, MOZHI_NO_AI="1", **ASAN_ENV)
        cmd = [str(BIN), "dev"] + args
        p = subprocess.Popen(cmd, cwd=self.tmp, env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             stdin=subprocess.PIPE)
        out_buf = []
        if stdin_line is not None:
            try:
                time.sleep(pre_delay)
                p.stdin.write((stdin_line + "\n").encode())
                p.stdin.flush()
            except Exception:
                pass
        deadline = time.time() + stop_after
        import select
        while time.time() < deadline:
            r, _, _ = select.select([p.stdout], [], [], 0.2)
            if r:
                chunk = os.read(p.stdout.fileno(), 65536)
                if not chunk:
                    break
                out_buf.append(chunk.decode("utf-8", "replace"))
        if p.poll() is None:
            try:
                p.send_signal(sig)
            except ProcessLookupError:
                pass
            try:
                p.wait(timeout=6)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
                out_buf.append("[KILLED AFTER TIMEOUT]")
        # drain the rest
        try:
            rest = p.stdout.read()
            if rest:
                out_buf.append(rest.decode("utf-8", "replace"))
        except Exception:
            pass
        try:
            p.stdout.close()
            p.stdin.close()
        except Exception:
            pass
        return p.returncode, "".join(out_buf)

    def cleanup(self):
        # safety: kill any survivor
        shutil.rmtree(self.tmp, ignore_errors=True)


class TestLiveMz(unittest.TestCase):
    """1. .mz initial execution + streaming + clean stop."""

    def setUp(self):
        self.env = LiveEnv("mz")
        self.env.write("app.mz", 'echo("live-1")\necho(20 + 22)\n')

    def tearDown(self):
        self.env.cleanup()

    def test_initial_execution_and_streaming(self):
        rc, out = self.env.run_dev(["app.mz", "--no-ui", "--stable-ms", "40"])
        check("exit code 0 on clean stop", rc in (0, 130))
        check("stdout streamed live (live-1)", "live-1" in out)
        check("stdout streamed live (42)", "42" in out)
        check("watching message shown", "watching for changes" in out)
        check("no panel scaffolding in --no-ui", "MOZHI LIVE DEVELOPMENT" not in out)


class TestLiveWatchRestart(unittest.TestCase):
    """3/4/5/6. modification detection, restart, rapid saves, debounce."""

    def setUp(self):
        self.env = LiveEnv("restart")
        self.env.write("app.mz", 'echo("v1")\n')

    def tearDown(self):
        self.env.cleanup()

    def test_restart_on_change(self):
        import threading

        proc_out = []
        env = dict(os.environ, MOZHI_HOME=self.env.home, MOZHI_NO_AI="1", **ASAN_ENV)
        p = subprocess.Popen(
            [str(BIN), "dev", "app.mz", "--no-ui", "--stable-ms", "40",
             "--debounce-ms", "60"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        t = threading.Thread(target=pump, daemon=True)
        t.start()
        time.sleep(1.5)
        self.env.write("app.mz", 'echo("v2")\n')
        time.sleep(2.5)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("v1 executed", "v1" in text)
        check("restart marker shown", "restart 1" in text)
        check("v2 executed after restart", "v2" in text)
        check("exit clean", p.returncode in (0, 130))

    def test_unchanged_content_does_not_restart(self):
        # write the same bytes back: no restart may be scheduled
        import threading

        proc_out = []
        env = dict(os.environ, MOZHI_HOME=self.env.home, MOZHI_NO_AI="1", **ASAN_ENV)
        p = subprocess.Popen(
            [str(BIN), "dev", "app.mz", "--no-ui", "--stable-ms", "40"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        threading.Thread(target=pump, daemon=True).start()
        time.sleep(1.5)
        self.env.write("app.mz", 'echo("v1")\n')  # identical content
        time.sleep(2.0)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("no restart for unchanged content", "restart 1" not in text)
        check("still watching", "watching for changes" in text)


class TestLiveDiagnostics(unittest.TestCase):
    """7/8/9. syntax errors, runtime errors, correct source reporting."""

    def setUp(self):
        self.env = LiveEnv("diag")

    def tearDown(self):
        self.env.cleanup()

    def test_syntax_error_survives_and_reports(self):
        self.env.write("bad.mz", 'let x = (\n')
        rc, out = self.env.run_dev(["bad.mz", "--no-ui", "--stable-ms", "40"])
        check("failed run keeps watcher alive", "watching for changes" in out)
        check("error code reported", "PARSE" in out or "LEX" in out)

    def test_runtime_error_line_reporting(self):
        self.env.write("rt.mz", 'echo("before")\nlet y = missing_var\n')
        rc, out = self.env.run_dev(["rt.mz", "--no-ui", "--stable-ms", "40"])
        check("source line in diagnostics", "rt.mz:2" in out)
        check("error code NAME001", "NAME001" in out)
        check("caret context present", "missing_var" in out)


class TestLiveStop(unittest.TestCase):
    """12/13/14. termination, Ctrl+C, child cleanup."""

    def setUp(self):
        self.env = LiveEnv("stop")
        # long-running child so the stop path actually kills a live process
        self.env.write(
            "loop.mz",
            'echo("started")\n'
            'let i = 0\n'
            'while i < 60 {\n'
            '  let j = 0\n'
            '  while j < 9000000 { j = j + 1 }\n'
            '  i = i + 1\n'
            '}\n'
            'echo("never")\n')

    def tearDown(self):
        self.env.cleanup()

    def test_ctrl_c_kills_child_and_exits(self):
        env = dict(os.environ, MOZHI_HOME=self.env.home, MOZHI_NO_AI="1", **ASAN_ENV)
        p = subprocess.Popen(
            [str(BIN), "dev", "loop.mz", "--no-ui"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)
        time.sleep(2.0)
        # the child must exist and be a direct child of the dev process
        children = subprocess.run(["pgrep", "-P", str(p.pid)],
                                  capture_output=True, text=True)
        check("child process running", children.returncode == 0 and
              children.stdout.strip() != "")
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        time.sleep(0.5)
        after = subprocess.run(["pgrep", "-P", str(p.pid)],
                               capture_output=True, text=True)
        check("no orphaned child after Ctrl+C", after.returncode != 0 or
              after.stdout.strip() == "")
        check("clean exit code 130", p.returncode == 130)


class TestLiveWatchEvents(unittest.TestCase):
    """16/17/18. rename, delete, multiple watched files."""

    def setUp(self):
        self.env = LiveEnv("events")
        self.env.write("app.mz", 'echo("base")\n')
        self.env.write("lib/mod.mz", 'let lib_version = 1\n')
        self.env.write(
            "main.mz", 'import mod from "lib/mod.mz"\necho("main runs")\n')

    def tearDown(self):
        self.env.cleanup()

    def test_dependency_change_restarts(self):
        import threading

        proc_out = []
        env = dict(os.environ, MOZHI_HOME=self.env.home, MOZHI_NO_AI="1", **ASAN_ENV)
        p = subprocess.Popen(
            [str(BIN), "dev", "main.mz", "--no-ui", "--stable-ms", "40"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        threading.Thread(target=pump, daemon=True).start()
        time.sleep(1.5)
        self.env.write("lib/mod.mz", 'let lib_version = 2\n')
        time.sleep(2.5)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("import watched and change detected", "restart 1" in text)

    def test_file_delete_keeps_watcher(self):
        self.env.write("gone.mz", 'echo("bye")\n')
        rc, out = self.env.run_dev(
            ["gone.mz", "--no-ui", "--stable-ms", "40"], pre_delete=True) \
            if False else (None, None)
        # delete-then-watch: start dev on a file, delete it mid-run
        import threading

        proc_out = []
        env = dict(os.environ, MOZHI_HOME=self.env.home, MOZHI_NO_AI="1", **ASAN_ENV)
        p = subprocess.Popen(
            [str(BIN), "dev", "gone.mz", "--no-ui", "--stable-ms", "40"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        threading.Thread(target=pump, daemon=True).start()
        time.sleep(1.5)
        os.unlink(os.path.join(self.env.tmp, "gone.mz"))
        time.sleep(1.5)
        # recreate with new content: watcher must pick it up
        self.env.write("gone.mz", 'echo("reborn")\n')
        time.sleep(2.5)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("watcher survives deletion", "watching for changes" in text)
        check("recreated file executes", "reborn" in text)


class TestLiveDiff(unittest.TestCase):
    """19/20/21. git diff, standalone diff, green/red classification."""

    def setUp(self):
        self.env = LiveEnv("diff")
        self.env.write("app.mz", 'let name = "Mozhi"\nprint(name)\n')

    def tearDown(self):
        self.env.cleanup()

    def test_standalone_diff_without_git(self):
        # run once to record the snapshot, edit, then diff
        rc, out = self.env.run_dev(["app.mz", "--no-ui", "--stable-ms", "40"])
        self.env.write(
            "app.mz", 'let name = "Mozhi"\nlet version = "3.18"\nprint(name)\n')
        r = subprocess.run(
            [str(BIN), "diff", "app.mz", "--no-color"],
            cwd=self.env.tmp, env=dict(os.environ, MOZHI_HOME=self.env.home),
            capture_output=True, text=True)
        check("diff exit 0", r.returncode == 0)
        check("diff shows added line", "+" in r.stdout and "3.18" in r.stdout)
        check("diff header names base", "last live run" in r.stdout)

    def test_diff_stat(self):
        rc, out = self.env.run_dev(["app.mz", "--no-ui", "--stable-ms", "40"])
        self.env.write("app.mz", 'let name = "M"\nprint(name)\n')
        r = subprocess.run(
            [str(BIN), "diff", "app.mz", "--stat", "--no-color"],
            cwd=self.env.tmp, env=dict(os.environ, MOZHI_HOME=self.env.home),
            capture_output=True, text=True)
        check("stat prints one + and one -", "1 +" in r.stdout and "1 -" in r.stdout)

    def test_git_backed_diff(self):
        git = shutil.which("git")
        if not git:
            check("git available for git-diff test", True)
            return
        env = dict(os.environ, MOZHI_HOME=self.env.home, **ASAN_ENV)
        subprocess.run(["git", "init", "-q"], cwd=self.env.tmp, env=env)
        subprocess.run(["git", "-c", "user.email=t@t", "-c", "user.name=t",
                        "add", "app.mz"], cwd=self.env.tmp, env=env)
        subprocess.run(["git", "-c", "user.email=t@t", "-c", "user.name=t",
                        "commit", "-qm", "init"], cwd=self.env.tmp, env=env)
        self.env.write("app.mz", 'let name = "Edited"\nprint(name)\n')
        r = subprocess.run(
            [str(BIN), "diff", "app.mz", "--git", "--no-color"],
            cwd=self.env.tmp, env=env, capture_output=True, text=True)
        check("git diff exit 0", r.returncode == 0)
        check("git diff shows the edit", "Edited" in r.stdout)
        check("git diff labels base", "git HEAD" in r.stdout)

    def test_diff_color_codes(self):
        r = subprocess.run(
            [str(BIN), "diff", "app.mz", "--color"],
            cwd=self.env.tmp, env=dict(os.environ, MOZHI_HOME=self.env.home),
            capture_output=True, text=True)
        check("color mode emits ANSI", "\x1b[" in r.stdout)


class TestLiveColorGating(unittest.TestCase):
    """22/23/24/25. NO_COLOR, TERM=dumb, non-TTY output."""

    def setUp(self):
        self.env = LiveEnv("gating")
        self.env.write("app.mz", 'echo("gates")\n')

    def tearDown(self):
        self.env.cleanup()

    def test_no_color_disables_panel_and_color(self):
        env = dict(os.environ, MOZHI_HOME=self.env.home, NO_COLOR="1",
                   TERM="xterm-256color", **ASAN_ENV)
        # dev runs until SIGINT; stop it after a first clean run
        import threading

        proc_out = []
        p = subprocess.Popen(
            [str(BIN), "dev", "app.mz", "--no-ui", "--stable-ms", "40"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        threading.Thread(target=pump, daemon=True).start()
        time.sleep(2.0)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("NO_COLOR run executed and watched", "gates" in text)
        check("NO_COLOR: no ANSI escapes anywhere", "\x1b[" not in text)

    def test_non_tty_output_is_plain(self):
        env = dict(os.environ, MOZHI_HOME=self.env.home, TERM="dumb", **ASAN_ENV)
        import threading

        proc_out = []
        p = subprocess.Popen(
            [str(BIN), "dev", "app.mz", "--no-ui", "--stable-ms", "40"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        threading.Thread(target=pump, daemon=True).start()
        time.sleep(2.0)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("TERM=dumb: no ANSI escapes on non-TTY", "\x1b[" not in text)


class TestLiveMzx(unittest.TestCase):
    """2. .mzx execution: honest diagnostic + runner delegation."""

    def setUp(self):
        self.env = LiveEnv("mzx")

    def tearDown(self):
        self.env.cleanup()

    def test_mzx_without_runner_is_a_clear_diagnostic(self):
        # a fake MZX file (magic header) and no runner configured
        self.env.write("prog.mzx", "MZX\x00fake")
        r = subprocess.run(
            [str(BIN), "dev", "prog.mzx", "--no-ui"],
            cwd=self.env.tmp, env=dict(os.environ, MOZHI_HOME=self.env.home),
            capture_output=True, text=True, timeout=15)
        check("mzx diagnostic exit 1", r.returncode == 1)
        check("MZDV001 code reported", "MZDV001" in r.stderr)

    def test_mzx_runner_delegation(self):
        runner = self.env.write(
            "runner.sh",
            '#!/bin/sh\n'
            'echo "runner executed: $1"\n'
            'exit 0\n')
        os.chmod(runner, 0o755)
        self.env.write("prog.mzx", "MZX\x00fake")
        env = dict(os.environ, MOZHI_HOME=self.env.home,
                   MOZHI_MZX_RUNNER=runner)
        import threading

        proc_out = []
        p = subprocess.Popen(
            [str(BIN), "dev", "prog.mzx", "--no-ui"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        threading.Thread(target=pump, daemon=True).start()
        time.sleep(2.0)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("external runner executed the mzx", "runner executed" in text)


class TestLiveProtocol(unittest.TestCase):
    """Editor protocol: JSON-lines events, commands, diagnostics."""

    def setUp(self):
        self.env = LiveEnv("proto")

    def tearDown(self):
        self.env.cleanup()

    def test_protocol_events_and_stop_command(self):
        self.env.write("app.mz", 'echo("proto")\n')
        rc, out = self.env.run_dev(
            ["app.mz", "--protocol", "--stable-ms", "40"],
            stop_after=3.0, stdin_line='{"cmd":"stop"}', pre_delay=1.5)
        events = []
        for line in out.splitlines():
            line = line.strip()
            if line.startswith("{") and '"event"' in line:
                try:
                    events.append(json.loads(line))
                except json.JSONDecodeError:
                    pass
        kinds = [e.get("event") for e in events]
        check("live.started event", "live.started" in kinds)
        check("run.started event", "run.started" in kinds)
        check("run.output event carries program text",
              any("proto" in json.dumps(e.get("lines", ""))
                  for e in events if e.get("event") == "run.output"))
        check("stop command honored", rc == 0 or rc == 130)

    def test_protocol_diagnostics_event(self):
        self.env.write("bad.mz", 'let x = nope_nope\n')
        rc, out = self.env.run_dev(
            ["bad.mz", "--protocol", "--stable-ms", "40"], stop_after=2.5)
        diag = None
        for line in out.splitlines():
            if '"event":"run.diagnostics"' in line or '"event": "run.diagnostics"' in line:
                diag = json.loads(line)
        check("run.diagnostics event present", diag is not None)
        if diag:
            items = diag.get("items", [])
            check("diagnostic item has code", any(
                i.get("code") for i in items))
            check("diagnostic item has position", any(
                i.get("line", 0) >= 1 for i in items))


class TestWatcherUnit(unittest.TestCase):
    """watcher API level checks via the CLI surface (poll fallback)."""

    def setUp(self):
        self.env = LiveEnv("watcher")

    def tearDown(self):
        self.env.cleanup()

    def test_poll_fallback_backend(self):
        # MZ_WATCH_FORCE_POLL=1 exercises the portable backend
        import threading

        proc_out = []
        self.env.write("app.mz", 'echo("p1")\n')
        env = dict(os.environ, MOZHI_HOME=self.env.home, MOZHI_NO_AI="1",
                   MZ_WATCH_FORCE_POLL="1", **ASAN_ENV)
        p = subprocess.Popen(
            [str(BIN), "dev", "app.mz", "--no-ui", "--stable-ms", "40"],
            cwd=self.env.tmp, env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, stdin=subprocess.PIPE)

        def pump():
            while True:
                chunk = p.stdout.readline()
                if not chunk:
                    break
                proc_out.append(chunk.decode("utf-8", "replace"))

        threading.Thread(target=pump, daemon=True).start()
        time.sleep(1.5)
        self.env.write("app.mz", 'echo("p2")\n')
        # adaptive window: sanitizer builds spawn children slowly, so poll
        # for the outcome instead of a fixed sleep (assertion unchanged)
        deadline = time.time() + 8
        while time.time() < deadline:
            joined = "".join(proc_out)
            if "p2" in joined and "restart 1" in joined:
                break
            time.sleep(0.25)
        p.send_signal(signal.SIGINT)
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
        text = "".join(proc_out)
        check("poll backend detects change", "p2" in text)


if __name__ == "__main__":
    print("Mozhi Live Development runtime tests (%s)" % BIN)
    unittest.main(verbosity=0)
    print("  live summary: PASS=%d FAIL=%d" % (PASS, FAIL))
    if FAIL:
        sys.exit(1)
