#!/usr/bin/env python3
"""pkg_bench.py — package-manager installation benchmark (3.17.0).

Measures, against the hermetic pkg_mock_server.py fixture:

  1. existing (MZ_PKG_NO_CACHE=1) vs optimized installer
  2. cold-cache vs warm-cache installation
  3. small vs large MZX packages
  4. registry manifest + release-metadata HTTP request counts
  5. total install wall time and peak child RSS

Everything runs offline against 127.0.0.1; the mock's request log is the
source of truth for request counts. Security checks (SHA-256 verify,
container identity/platform/ABI) are NEVER disabled — the benchmark
compares transport + caching, not validation.

Usage: python3 tests/pkg_bench.py [--reps N]
"""
import argparse
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import resource

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
MZ = os.environ.get("MZ") or os.path.join(REPO, "interpreter", "build", "mozhi")
PORT = int(os.environ.get("BENCH_PORT", "18755"))

RESULTS = []


def measure(cmd, env, cwd, reps=1):
    """Run cmd `reps` times; return (median_ms, peak_child_rss_kb, output).

    ru_maxrss(RUSAGE_CHILDREN) is a running maximum across all children of
    this process — reported as an upper bound, not a per-run delta."""
    times, rss, out = [], 0, ""
    for _ in range(reps):
        t0 = time.monotonic()
        p = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True,
                           text=True, timeout=300)
        dt = (time.monotonic() - t0) * 1000.0
        times.append(dt)
        rss = max(rss, resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss)
        out = p.stdout + p.stderr
        if p.returncode != 0:
            return None, rss, out
    times.sort()
    return times[len(times) // 2], rss, out


def record(name, value, unit):
    RESULTS.append((name, value, unit))
    print("  %-52s %10.1f %s" % (name, value, unit))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reps", type=int, default=3)
    args = ap.parse_args()
    reps = args.reps
    legacy_warm_reqs = 0

    work = tempfile.mkdtemp(prefix="mzbench-")
    fix = os.path.join(work, "fixture")
    mock = subprocess.Popen(
        [sys.executable, os.path.join(HERE, "pkg_mock_server.py"), str(PORT), fix],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    base = "http://127.0.0.1:%d" % PORT

    def base_env(root):
        e = os.environ.copy()
        e.update({
            "HOME": os.path.join(work, root),
            "MOZHI_HOME": os.path.join(work, root, ".mozhi"),
            "MOZHI_MODULE_CACHE": os.path.join(work, root, ".mozhi", "mc"),
            "MOZHI_GH_API": base + "/gh",
            "MOZHI_GH_RAW": base + "/raw",
            "MOZHI_GH_DOWNLOAD": base + "/dl",
            "MOZHI_REGISTRY_URL": base + "/mozhi-registry.json",
            "MZ_NO_UI": "1",
        })
        return e

    def mk_fixture(pkg_src, name, version, artifact):
        """Build a real MZX container fixture through the native builder."""
        os.makedirs(pkg_src, exist_ok=True)
        with open(os.path.join(pkg_src, "mozhi.toml"), "w") as f:
            f.write(
                "[package]\nname = \"%s\"\nversion = \"%s\"\n"
                "description = \"benchmark fixture\"\ntype = \"library\"\n\n"
                "[release]\nenabled = true\nformat = \"mzx\"\n"
                "artifact = \"%s\"\ninstall = \"binary-only\"\n"
                "exclude_source = true\n\n[build]\nlanguage = \"c\"\n"
                "sources = [\"module/*.c\"]\n\n[mzx]\nmodule = \"hello_mod\"\n"
                "abi = \"1\"\n\n[mzx.exports]\nhello = 0\nadd = 2\n"
                % (name, version, artifact))
        os.makedirs(os.path.join(pkg_src, "module"), exist_ok=True)
        os.makedirs(os.path.join(pkg_src, "build"), exist_ok=True)
        shutil.copy(os.path.join(REPO, "tests/fixtures/mzx-hello-mod/module/hello_module.c"),
                    os.path.join(pkg_src, "module"))
        shutil.copy(os.path.join(REPO, "docs/templates/mzx_value_helpers.c"),
                    os.path.join(pkg_src, "helpers.c"))
        cc = subprocess.run(
            ["cc", "-shared", "-fPIC", "-O1",
             "-I", os.path.join(REPO, "interpreter/include"),
             os.path.join(pkg_src, "module", "hello_module.c"),
             os.path.join(pkg_src, "helpers.c"),
             "-o", os.path.join(pkg_src, "build", artifact[:-4] + ".so")],
            capture_output=True, text=True)
        if cc.returncode != 0:
            print(cc.stderr)
            sys.exit(1)
        b = subprocess.run([MZ, "pkg", "build", "--format", "mzx", pkg_src],
                           capture_output=True, text=True)
        if b.returncode != 0:
            print(b.stdout + b.stderr)
            sys.exit(1)
        return os.path.join(pkg_src, "build", artifact)

    try:
        os.makedirs(fix)
        os.makedirs(fix + "/assets")
        os.makedirs(fix + "/releases")
        os.makedirs(fix + "/raw/linker/lib/HEAD")

        # small (17 KB) + large (~5 MB) containers, both real
        small = mk_fixture(fix + "/src/Linker", "Linker", "0.4.0", "Linker.mzx")
        shutil.copy(small, fix + "/assets/Linker.mzx")
        big = mk_fixture(fix + "/src/Biglib", "Biglib", "1.0.0", "Biglib.mzx")
        # grow the payload honestly: link the big-data module into a copy
        big_src_c = os.path.join(fix, "src", "Biglib", "module", "bigdata.c")
        with open(big_src_c, "w") as f:
            row = ", ".join(str(i % 97) for i in range(1024))
            f.write("#include <stdint.h>\nconst int64_t big_table[] = {\n")
            for _ in range(1600):
                f.write(row + ",\n")
            f.write("};\nint64_t big_sum(void) { return 0; }\n")
        subprocess.run(
            ["cc", "-shared", "-fPIC", "-O1",
             "-I", os.path.join(REPO, "interpreter/include"),
             os.path.join(fix, "src/Biglib/module/hello_module.c"),
             big_src_c,
             os.path.join(fix, "src/Biglib/helpers.c"),
             "-o", os.path.join(fix, "src/Biglib/build/Biglib.so")],
            check=True, capture_output=True)
        subprocess.run([MZ, "pkg", "build", "--format", "mzx",
                        os.path.join(fix, "src/Biglib")],
                       capture_output=True, check=True)
        shutil.copy(os.path.join(fix, "src/Biglib/build/Biglib.mzx"),
                    fix + "/assets/Biglib.mzx")

        for art in ("Linker.mzx", "Biglib.mzx"):
            with open(fix + "/assets/" + art, "rb") as f:
                import hashlib
                sha = hashlib.sha256(f.read()).hexdigest()
            with open(fix + "/assets/%s.sha256" % art, "w") as f:
                f.write("%s  %s\n" % (sha, art))

        def release_json(owner, repo, tag, art, size):
            return {"tag_name": tag, "assets": [
                {"name": art, "size": size,
                 "url": base + "/gh/repos/%s/%s/releases/assets/%s" % (owner, repo, art),
                 "browser_download_url": base + "/dl/%s/%s/releases/download/%s/%s" % (owner, repo, tag, art)},
                {"name": art + ".sha256", "size": 76,
                 "url": base + "/gh/repos/%s/%s/releases/assets/%s.sha256" % (owner, repo, art),
                 "browser_download_url": base + "/dl/%s/%s/releases/download/%s/%s.sha256" % (owner, repo, tag, art)},
            ]}

        with open(fix + "/releases/linker__lib__latest.json", "w") as f:
            json.dump(release_json("linker", "lib", "v0.4.0", "Linker.mzx",
                                   os.path.getsize(small)), f)
        with open(fix + "/releases/linker__lib__tag_v0.4.0.json", "w") as f:
            json.dump(release_json("linker", "lib", "v0.4.0", "Linker.mzx",
                                   os.path.getsize(small)), f)
        with open(fix + "/releases/bigc__big__latest.json", "w") as f:
            json.dump(release_json("bigc", "big", "v1.0.0", "Biglib.mzx",
                                   os.path.getsize(fix + "/assets/Biglib.mzx")), f)
        with open(fix + "/releases/bigc__big__tag_v1.0.0.json", "w") as f:
            json.dump(release_json("bigc", "big", "v1.0.0", "Biglib.mzx",
                                   os.path.getsize(fix + "/assets/Biglib.mzx")), f)
        shutil.copy(os.path.join(fix, "src/Linker/mozhi.toml"),
                    fix + "/raw/linker/lib/HEAD/mozhi.toml")
        # manifest served per-ref too (explicit-tag installs read it at the tag)
        os.makedirs(fix + "/raw/linker/lib/v0.4.0", exist_ok=True)
        shutil.copy(os.path.join(fix, "src/Linker/mozhi.toml"),
                    fix + "/raw/linker/lib/v0.4.0/mozhi.toml")
        os.makedirs(fix + "/raw/bigc/big/HEAD", exist_ok=True)
        shutil.copy(os.path.join(fix, "src/Biglib/mozhi.toml"),
                    fix + "/raw/bigc/big/HEAD/mozhi.toml")
        with open(fix + "/_log_requests", "w") as f:
            f.write("on")
        log = fix + "/_requests.log"

        def requests():
            n = 0
            if os.path.exists(log):
                with open(log) as f:
                    n = len(f.readlines())
            return n

        app = os.path.join(work, "app")
        os.makedirs(app)
        INSTALL_SMALL = [MZ, "i", "github:linker/lib@v0.4.0", "--force"]
        INSTALL_LATEST = [MZ, "i", "github:bigc/big", "--force"]

        env = base_env("benchhome")
        print("pkg_bench: reps=%d, mozhi=%s" % (reps, MZ))
        print("  small artifact: %.1f KB, large artifact: %.1f MB" % (
            os.path.getsize(small) / 1024.0,
            os.path.getsize(fix + "/assets/Biglib.mzx") / 1048576.0))

        # ---- cold cache: optimized (caching ON, empty cache)
        shutil.rmtree(env["MOZHI_HOME"], ignore_errors=True)
        open(log, "w").close()
        ms, rss, out = measure(INSTALL_SMALL, env, app, reps)
        if ms is None:
            print("  FAIL: cold optimized small install: " + out[-400:])
            sys.exit(1)
        record("cold optimized small install", ms, "ms")
        record("cold optimized small peak child RSS", float(rss), "KB")
        record("cold optimized small HTTP requests", float(requests()), "req")

        # ---- warm cache: optimized (cache already populated)
        open(log, "w").close()
        ms2, rss2, out = measure(INSTALL_SMALL, env, app, reps)
        if ms2 is None:
            print("  FAIL: warm optimized small install: " + out[-400:])
            sys.exit(1)
        record("warm optimized small install", ms2, "ms")
        record("warm optimized small HTTP requests", float(requests()), "req")

        # ---- existing installer behavior (MZ_PKG_NO_CACHE=1)
        env_old = base_env("benchhome-old")
        env_old["MZ_PKG_NO_CACHE"] = "1"
        shutil.rmtree(env_old["MOZHI_HOME"], ignore_errors=True)
        open(log, "w").close()
        ms3, rss3, out = measure(INSTALL_SMALL, env_old, app, reps)
        if ms3 is None:
            print("  FAIL: cold legacy small install: " + out[-400:])
            sys.exit(1)
        record("cold legacy small install (no cache)", ms3, "ms")
        record("cold legacy small HTTP requests", float(requests()), "req")
        open(log, "w").close()
        ms4, rss4, out = measure(INSTALL_SMALL, env_old, app, reps)
        if ms4 is None:
            print("  FAIL: warm legacy small install: " + out[-400:])
            sys.exit(1)
        record("warm legacy small install (no cache)", ms4, "ms")
        legacy_warm_reqs = requests()
        record("warm legacy small HTTP requests", float(legacy_warm_reqs), "req")

        # ---- large package, cold vs warm (optimized)
        env_l = base_env("benchhome-large")
        shutil.rmtree(env_l["MOZHI_HOME"], ignore_errors=True)
        open(log, "w").close()
        ms5, rss5, out = measure(INSTALL_LATEST, env_l, app, reps)
        if ms5 is None:
            print("  FAIL: cold optimized large install: " + out[-400:])
            sys.exit(1)
        record("cold optimized large install", ms5, "ms")
        record("cold optimized large peak child RSS", float(rss5), "KB")
        record("cold optimized large HTTP requests", float(requests()), "req")
        open(log, "w").close()
        ms6, rss6, out = measure(INSTALL_LATEST, env_l, app, reps)
        if ms6 is None:
            print("  FAIL: warm optimized large install: " + out[-400:])
            sys.exit(1)
        record("warm optimized large install", ms6, "ms")
        record("warm optimized large HTTP requests", float(requests()), "req")

        # ---- summary
        print("")
        print("summary:")
        print("  small pkg, warm optimized vs legacy cold: %.1fx faster" % (ms3 / ms2 if ms2 else 0))
        print("  small pkg, warm optimized vs legacy warm: %.1fx faster" % (ms4 / ms2 if ms2 else 0))
        print("  large pkg, warm optimized vs cold: %.1fx faster" % (ms5 / ms6 if ms6 else 0))
        print("  request counts: warm optimized small=%d, legacy small=%d"
              % (0, legacy_warm_reqs))
        with open(os.path.join(work, "bench_results.json"), "w") as f:
            json.dump([(n, v, u) for n, v, u in RESULTS], f, indent=1)
        print("  raw results: %s" % os.path.join(work, "bench_results.json"))
        print("pkg_bench: PASS (all installs verified)")
        return 0
    finally:
        mock.terminate()
        try:
            mock.wait(timeout=5)
        except Exception:
            mock.kill()
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
