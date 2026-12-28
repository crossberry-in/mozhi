#!/usr/bin/env python3
"""tera package ecosystem tests (v3.20.0-tera).

Covers, against a LOCAL mock of the MZLib registry API (no live network):
  - manifest filename migration (mzpkg.toml > mozhi.toml > mz.toml > package.toml)
  - `mz pkg create` auto-verification (manifest + sources + registry name check)
  - `mz pkg verify --full`: verified pass, report JSON, registry check
  - `mz pkg verify --full`: parse failure blocks with verified:false
  - `mz search`: MZLib registry client rows from the mock
  - `mz pkg publish --dry-run`: bundle artifacts + exit codes
  - publish idempotency: a version already on the registry must block

Run: python3 tests/pkg_publish_test.py
(needs the interpreter binary — MOZHI_BIN or interpreter/build/mozhi)
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BIN = Path(os.environ.get("MOZHI_BIN", ROOT / "interpreter/build/mozhi")).resolve()

PASS = 0
FAIL = 0


def check(name, cond, detail=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"  ok   {name}")
    else:
        FAIL += 1
        print(f"  FAIL {name} {detail}")


def run(args, cwd, env_extra=None, timeout=90):
    env = dict(os.environ)
    env.setdefault("HOME", cwd)          # hermetic: no user ~/.mozhi state
    env.pop("MOZHI_PACKAGES", None)
    # default every run to the mock registry (explicit MOZHI_MZLIB_URL in
    # env_extra still wins)
    for k, v in MZLIB_ENV.items():
        env.setdefault(k, v)
    if env_extra:
        env.update(env_extra)
    p = subprocess.run([str(BIN)] + args, cwd=cwd, env=env,
                       capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr


# --------------------------------------------------------------------------
# mock MZLib registry (documented envelope + schema of mzlib.vercel.app)
# --------------------------------------------------------------------------

REGISTRY = {
    "mz_http": {
        "name": "mz_http", "owner": "mozhi-cb", "fullName": "mozhi-cb/mz-http",
        "version": "2.0.0", "description": "HTTP client helpers",
        "install": "mz i github:mozhi-cb/mz-http", "manifestFile": "mozhi.toml",
        "verified": True, "type": "library", "binaryOnlyMZX": True,
        "abi": 2, "platforms": ["linux-x86_64"], "category": "Network",
        "tags": ["http", "client"],
    },
    "mz_json": {
        "name": "mz_json", "owner": "mozhi-cb", "fullName": "mozhi-cb/mz-json",
        "version": "1.0.0", "description": "JSON helpers",
        "install": "mz i github:mozhi-cb/mz-json", "manifestFile": "mozhi.toml",
        "verified": True, "type": "library", "binaryOnlyMZX": False,
        "abi": 0, "platforms": [], "category": "Data Formats",
        "tags": ["json"],
    },
}


class MockHandler(BaseHTTPRequestHandler):
    def log_message(self, *a):     # silence
        pass

    def _json(self, obj, code=200):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/api/health":
            self._json({"success": True, "data": {
                "service": "mz lib", "dataMode": "github",
                "counts": {"packages": len(REGISTRY), "verified": len(REGISTRY),
                           "categories": 11}}})
        elif self.path.startswith("/api/search"):
            q = ""
            if "q=" in self.path:
                q = self.path.split("q=", 1)[1].split("&")[0].lower()
            hits = [p for n, p in REGISTRY.items()
                    if q in n.lower() or q in p["description"].lower()]
            self._json({"success": True, "data": hits})
        elif self.path.startswith("/api/packages/"):
            name = self.path.rsplit("/", 1)[1]
            if name in REGISTRY:
                self._json({"success": True, "data": REGISTRY[name]})
            else:
                self._json({"success": False, "data": None, "meta": None,
                            "error": {"code": "NOT_FOUND",
                                      "message": f"No package named \"{name}\" "
                                                 "in the index."}}, 200)
        else:
            self._json({"success": False, "error": {"code": "NOT_FOUND"}}, 404)

    def do_POST(self):
        # documented missing API: the hosted registry serves no publish
        # endpoint; the mock mirrors the production 404-shaped answer
        self._json({"success": False, "error": {"code": "NOT_IMPLEMENTED",
                   "message": "publish endpoint not supported"}}, 404)


@__import__("contextlib").contextmanager
def mock_registry():
    srv = ThreadingHTTPServer(("127.0.0.1", 0), MockHandler)
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    yield f"http://127.0.0.1:{port}"
    srv.shutdown()


MZLIB_ENV = {}   # filled by the fixture below


def mzlib(**extra):
    env = dict(MZLIB_ENV)
    env.update(extra)
    return env


# --------------------------------------------------------------------------
# fixtures
# --------------------------------------------------------------------------

def scaffold(name, manifest="mzpkg.toml", version="0.1.0"):
    """minimal but complete package for verification runs"""
    pkg = Path(name)
    pkg_name = pkg.name            # package name = the directory's name
    (pkg / "src").mkdir(parents=True, exist_ok=True)
    (pkg / "tests").mkdir(parents=True, exist_ok=True)
    manifest_body = ""
    if manifest == "mzpkg.toml":
        manifest_body = (
            '[package]\nname = "%s"\nversion = "%s"\n'
            'description = "tera test package"\nmain = "src/main.mz"\n'
            'type = "library"\nmozhi = "3.20"\n\n[source]\nlanguage = "mz"\n'
            '\n[registry]\npublish = true\n\n[dependencies]\n' % (pkg_name, version))
    elif manifest == "mz.toml" or manifest == "mozhi.toml":
        manifest_body = (
            '[package]\nname = "%s"\nversion = "%s"\n'
            'main = "src/main.mz"\ntype = "library"\n' % (pkg_name, version))
    elif manifest == "package.toml":
        manifest_body = (
            '[package]\nname = "%s"\nversion = "%s"\n'
            'entry = "src/main.mz"\ntype = "library"\n' % (pkg_name, version))
    (pkg / manifest).write_text(manifest_body)
    (pkg / "src/main.mz").write_text(
        "pub fn hello() {\n    return \"hello from %s\"\n}\n\n"
        "pub fn add(a, b) {\n    return a + b\n}\n" % pkg_name)
    (pkg / ("tests/%s.test.mz" % pkg_name)).write_text(
        'import tool from "../src/main.mz"\n'
        'assert_eq(tool.add(1, 2), 3, "add works")\n'
        'assert_eq(tool.hello() != "", true, "hello works")\n')
    return pkg


# --------------------------------------------------------------------------
# suites
# --------------------------------------------------------------------------

def test_manifest_migration(work):
    print("suite: manifest filename migration")
    rc, out = run(["pkg", "verify", "--full", "--offline", "pmzpkg"],
                  work, mzlib(MOZHI_MZLIB_URL="http://127.0.0.1:1"))
    rep = json.loads((work / "pmzpkg/build/verify-report.json").read_text())
    check("mzpkg.toml is canonical", rep["package"]["manifest"] == "mzpkg.toml"
          and rep["package"]["manifestCanonical"] is True, out)

    # mz.toml alias accepted
    pkg = scaffold(work / "pmz", manifest="mz.toml")
    rc, out = run(["pkg", "verify", "--full", "--offline", "pmz"], work)
    rep = json.loads((pkg / "build/verify-report.json").read_text())
    check("mz.toml alias accepted", rep["package"]["manifest"] == "mz.toml", out)

    # legacy package.toml accepted + flagged
    pkg = scaffold(work / "plegacy", manifest="package.toml")
    rc, out = run(["pkg", "verify", "--full", "--offline", "plegacy"], work)
    rep = json.loads((pkg / "build/verify-report.json").read_text())
    check("legacy package.toml accepted",
          rep["package"]["manifest"] == "package.toml", out)
    check("legacy form flagged in report",
          any("migrate to mzpkg.toml" in c["detail"]
              for c in rep["checks"] if c["id"] == "V01"), out)

    # precedence: mzpkg.toml wins when several exist
    pkg = scaffold(work / "pprec", manifest="mzpkg.toml")
    (pkg / "mozhi.toml").write_text(
        '[package]\nname = "wrong-name"\nversion = "9.9.9"\n'
        'main = "src/main.mz"\n')
    rc, out = run(["pkg", "verify", "--full", "--offline", "pprec"], work)
    rep = json.loads((pkg / "build/verify-report.json").read_text())
    check("mzpkg.toml wins precedence",
          rep["package"]["manifest"] == "mzpkg.toml"
          and rep["package"]["name"] == "pprec", out)

    # import-time resolution accepts the new manifest names
    inst = work / "import-root"
    (inst / "pmzpkg").mkdir(parents=True, exist_ok=True)
    shutil.copytree(work / "pmzpkg", inst / "pmzpkg", dirs_exist_ok=True)
    (work / "probe_import.mz").write_text(
        'import pmzpkg\nprint("imported:", pmzpkg.hello())\n')
    rc, out = run(["run", "probe_import.mz"], work,
                  {"MOZHI_PACKAGES": str(inst)})
    check("import resolves mzpkg.toml package", rc == 0, out)


def test_create_auto_verify(work):
    print("suite: pkg create auto-verification")
    rc, out = run(["pkg", "create", "auto-pkg", "--mzpkg", "--layout",
                   "external"], work)
    check("create exits 0", rc == 0, out)
    check("auto-verify manifest OK", "manifest        OK" in out, out)
    check("auto-verify sources OK", "sources         OK" in out, out)
    check("auto-verify registry OK (mock)", "registry        OK" in out, out)
    check("scaffold manifest is mzpkg.toml",
          (work / "auto-pkg/mzpkg.toml").exists(), out)
    check("external layout has workflows",
          (work / "auto-pkg/.github/workflows/verify.yml").exists(), out)
    # unit tests of the scaffold pass via the pipeline
    rc, out = run(["pkg", "verify", "--full", "auto-pkg"], work)
    rep = json.loads((work / "auto-pkg/build/verify-report.json").read_text())
    check("scaffold verifies clean", rep["summary"]["verified"] is True, out)


def test_verify_full(work):
    print("suite: verify --full pass + fail paths")
    pkg = scaffold(work / "vfull")
    rc, out = run(["pkg", "verify", "--full", "vfull"], work)
    rep = json.loads((pkg / "build/verify-report.json").read_text())
    check("verified pass exit 0", rc == 0, out)
    check("report schema", rep["schema"] == "mozhi-verify-report/1", out)
    check("registry base recorded",
          rep["registry"]["base"].startswith("http://127.0.0.1:"), out)
    ids = [c["id"] for c in rep["checks"]]
    for cid in ["V01", "V02", "V03", "V04", "V08", "V09", "V11", "V12",
                "V15", "VRG"]:
        check(f"check {cid} present", cid in ids, str(ids))
    check("V15 installation test passed",
          any(c["id"] == "V15" and c["status"] == "pass"
              for c in rep["checks"]), out)
    check("compat constraint satisfied",
          any(c["id"] == "V11" and c["status"] == "pass"
              for c in rep["checks"]), out)

    # parse failure must block
    pkg = scaffold(work / "vbroken")
    (pkg / "src/broken.mz").write_text("fn broken( {\n")
    rc, out = run(["pkg", "verify", "--full", "vbroken"], work)
    rep = json.loads((pkg / "build/verify-report.json").read_text())
    check("parse failure exit 1", rc == 1, out)
    check("parse failure not verified",
          rep["summary"]["verified"] is False, out)

    # unsatisfiable compat constraint blocks
    pkg = scaffold(work / "vcompat")
    body = (pkg / "mzpkg.toml").read_text().replace("mozhi = \"3.20\"",
                                                    "mozhi = \"9.0\"")
    (pkg / "mzpkg.toml").write_text(body)
    rc, out = run(["pkg", "verify", "--full", "vcompat"], work)
    check("unsatisfiable mozhi constraint exits 1", rc == 1, out)
    check("constraint error reported", "requires Mozhi 9.0" in out, out)

    # unreachable registry blocks when --require-registry
    rc, out = run(["pkg", "verify", "--full", "--require-registry",
                   "vfull"], work, {"MOZHI_MZLIB_URL": "http://127.0.0.1:1"})
    check("unreachable registry + require-registry exits 1", rc == 1, out)


def test_search(work):
    print("suite: mz search via MZLib client")
    rc, out = run(["search", "http"], work)
    check("search exit 0", rc == 0, out)
    check("registry row shown", "mz_http" in out and "verified" in out, out)
    check("install hint shown", "mz i github:mozhi-cb/mz-http" in out, out)
    rc, out = run(["search", "json"], work)
    check("json search hits mz_json", "mz_json" in out, out)


def test_publish(work):
    print("suite: pkg publish dry-run + idempotency")
    pkg = scaffold(work / "pub-ok", version="0.3.0")
    rc, out = run(["pkg", "publish", "pub-ok", "--dry-run",
                   "--repo", "mozhi-cb/pub-ok"], work)
    check("dry-run exit 0", rc == 0, out)
    bundle = pkg / "build/publish"
    check("registry-entry.json written",
          (bundle / "registry-entry.json").exists(), out)
    if (bundle / "registry-entry.json").exists():
        meta = json.loads((bundle / "registry-entry.json").read_text())
        check("metadata name", meta["name"] == "pub-ok", out)
        check("metadata fullName", meta["fullName"] == "mozhi-cb/pub-ok", out)
        check("metadata install hint",
              meta["install"] == "mz i github:mozhi-cb/pub-ok", out)
        check("metadata manifestFile", meta["manifestFile"] == "mzpkg.toml", out)
        check("metadata not self-verified", meta["verified"] is False, out)
    check("checksums staged", (bundle / "checksums-sha256.txt").exists(), out)
    check("verify report staged", (bundle / "verify-report.json").exists(), out)

    # verification failure blocks publishing
    pkg2 = scaffold(work / "pub-blocked")
    (pkg2 / "src/broken.mz").write_text("fn broken( {\n")
    rc, out = run(["pkg", "publish", "pub-blocked", "--dry-run"], work)
    check("failed verification blocks publish", rc == 1, out)
    check("blocked diag present", "publish blocked" in out, out)

    # idempotency: same name+version on the registry must block
    pkg3 = scaffold(work / "mz_http", version="2.0.0")
    rc, out = run(["pkg", "publish", "mz_http", "--dry-run"], work)
    check("already-published version blocks", rc == 1, out)
    check("idempotency message", "already published" in out, out)

    # different version of a registered name is allowed (new release)
    pkg4 = scaffold(work / "mz_http", version="3.0.0")
    rc, out = run(["pkg", "publish", "mz_http", "--dry-run"], work)
    check("new version passes idempotency", rc == 0, out)
    check("new version warning present", "previous version" in out, out)


def main():
    global MZLIB_ENV
    if not BIN.exists():
        print(f"mozhi binary not found at {BIN} — build it first")
        return 1
    work = Path(tempfile.mkdtemp(prefix="mozhi-publish-tests-"))
    print(f"work dir: {work}")
    with mock_registry() as base:
        MZLIB_ENV = {"MOZHI_MZLIB_URL": base}
        # scaffold the migration fixtures before the suites run
        scaffold(work / "pmzpkg", manifest="mzpkg.toml")
        test_manifest_migration(work)
        test_create_auto_verify(work)
        test_verify_full(work)
        test_search(work)
        test_publish(work)
    shutil.rmtree(work, ignore_errors=True)
    print(f"\npkg_publish: {PASS} passed, {FAIL} failed")
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
