#!/usr/bin/env python3
"""Mock registry + GitHub API server for the Mozhi package manager tests.

Routes (all under a fixture directory):
  /mozhi-registry.json                 -> registry JSON
  /gh/repos/<o>/<r>/releases/latest    -> release JSON
  /gh/repos/<o>/<r>/releases/tags/<t>  -> release JSON
  /assets/<file>                       -> asset bytes
  /libs/<path>                         -> legacy single-file library bytes

Usage: pkg_mock_server.py <port> <fixture_dir>
Fixture layout:
  fixture/registry.json
  fixture/releases/<owner>__<repo>__latest.json      (and __<tag>.json)
  fixture/assets/<file>
  fixture/libs/<path>
"""
import json
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1])
FIXTURE = sys.argv[2]


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):  # quieter tests
        pass

    def _log(self):
        """Append the request line to <fixture>/_requests.log when the
        marker file exists (used by the fast-install benchmark/tests to
        count HTTP round trips)."""
        if os.path.exists(os.path.join(FIXTURE, "_log_requests")):
            with open(os.path.join(FIXTURE, "_requests.log"), "a") as f:
                f.write("%s %s\n" % (self.command, self.path.split("?")[0]))

    def _private_ok(self, owner, repo):
        """When fixture/private/<owner>__<repo> exists, the repo is
        private: unauthenticated requests get 404 (GitHub-style), wrong
        tokens 401, the exact token in the marker file passes."""
        marker = os.path.join(FIXTURE, "private", f"{owner}__{repo}")
        if not os.path.exists(marker):
            return True
        want = ""
        with open(marker) as f:
            want = f.read().strip()
        auth = self.headers.get("Authorization") or ""
        if auth == "Bearer " + want:
            return True
        if auth.startswith("Bearer "):
            self._send(401, '{"message": "Bad credentials"}', "application/json")
        else:
            self._send(404, '{"message": "Not Found"}', "application/json")
        return False

    def _send(self, code, body, ctype):
        if isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _fixture(self, sub):
        return os.path.join(FIXTURE, sub)

    def do_POST(self):
        """Publish-side endpoints: release creation + asset upload.
        State is recorded under <fixture>/published/ so tests can assert
        on exactly what a publish produced."""
        path = self.path.split("?")[0]
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length) if length else b""

        # POST /gh/repos/<o>/<r>/releases  -> create release
        parts = path.strip("/").split("/")
        if len(parts) == 5 and parts[:2] == ["gh", "repos"] and parts[4] == "releases":
            owner, repo = parts[2], parts[3]
            pubdir = self._fixture(os.path.join("published", f"{owner}__{repo}"))
            os.makedirs(pubdir, exist_ok=True)
            try:
                meta = json.loads(body or b"{}")
            except Exception:
                meta = {}
            tag = meta.get("tag_name", "unknown")
            release = {
                "tag_name": tag,
                "name": meta.get("name", tag),
                "html_url": f"http://127.0.0.1:{PORT}/gh/repos/{owner}/{repo}/releases/{tag}",
                # GitHub-style upload template: gh.js strips {?name,label} and appends ?name=<file>
                "upload_url": f"http://127.0.0.1:{PORT}/gh/repos/{owner}/{repo}/releases/{tag}/assets{{?name,label}}",
                "assets": [],
            }
            with open(os.path.join(pubdir, "release.json"), "w") as f:
                json.dump({"meta": meta, "release": release}, f, indent=2)
            return self._send(201, json.dumps(release), "application/json")

        # POST /gh/repos/<o>/<r>/releases/<tag>/assets?name=<file> -> upload
        if len(parts) == 7 and parts[:2] == ["gh", "repos"] and parts[4] == "releases" and parts[6] == "assets":
            owner, repo, tag = parts[2], parts[3], parts[5]
            name = self.path.split("name=")[1].split("&")[0]
            pubdir = self._fixture(os.path.join("published", f"{owner}__{repo}"))
            os.makedirs(pubdir, exist_ok=True)
            with open(os.path.join(pubdir, name), "wb") as f:
                f.write(body)
            # keep the release.json asset list in sync
            rj = os.path.join(pubdir, "release.json")
            if os.path.exists(rj):
                with open(rj) as f:
                    state = json.load(f)
                state["release"]["assets"].append({
                    "name": name, "size": len(body),
                    "browser_download_url": f"http://127.0.0.1:{PORT}/assets/published__{owner}__{repo}__{name}",
                })
                with open(rj, "w") as f:
                    json.dump(state, f, indent=2)
            url = f"http://127.0.0.1:{PORT}/assets/published__{owner}__{repo}__{name}"
            return self._send(201, json.dumps({
                "name": name, "size": len(body), "browser_download_url": url,
            }), "application/json")

        return self._send(404, "not found", "text/plain")

    def do_GET(self):
        self._log()
        path = self.path.split("?")[0]

        # --- MZLib API surface (registry-config + pkg add tests; additive,
        # --- fixture-driven, envelope matches docs/tera/MZLIB_API_NOTES.md)
        if path == "/registry-config.json":
            p = self._fixture("registry-config.json")
            if os.path.exists(p):
                with open(p, "rb") as f:
                    return self._send(200, f.read(), "application/json")
            return self._send(404, "no config fixture", "text/plain")

        if path == "/api/health":
            p = self._fixture("mzlib/health.json")
            if os.path.exists(p):
                with open(p, "rb") as f:
                    return self._send(200, f.read(), "application/json")
            return self._send(500, '{"success":false}', "application/json")

        if path == "/api/search":
            q = ""
            for kv in self.path.split("?")[1].split("&") if "?" in self.path else []:
                if kv.startswith("q="):
                    q = kv[2:].lower()
            p = self._fixture("mzlib/packages.json")
            if not os.path.exists(p):
                return self._send(200, '{"success":true,"data":[]}', "application/json")
            with open(p) as f:
                pkgs = json.load(f)
            if isinstance(pkgs, dict):      # tolerate map-shaped fixtures
                pkgs = list(pkgs.values())
            hits = []
            for rec in pkgs:
                hay = " ".join([
                    rec.get("name", ""), rec.get("description", ""),
                    rec.get("owner", ""), " ".join(rec.get("tags", [])),
                ]).lower()
                if not q or q in hay:
                    hits.append(rec)
            return self._send(200, json.dumps({"success": True, "data": hits}),
                              "application/json")

        if path.startswith("/api/packages/"):
            name = path[len("/api/packages/"):]
            p = self._fixture("mzlib/packages.json")
            rec = None
            if os.path.exists(p):
                with open(p) as f:
                    pkgs = json.load(f)
                if isinstance(pkgs, dict):
                    pkgs = list(pkgs.values())
                # exact-name lookup; list order models the registry index
                for candidate in pkgs:
                    if candidate.get("name") == name:
                        rec = candidate
                        break
            if rec is None:
                return self._send(200, json.dumps({
                    "success": False, "data": None, "meta": None,
                    "error": {"code": "NOT_FOUND",
                              "message": 'No package named "%s" in the index.' % name},
                }), "application/json")
            return self._send(200, json.dumps({"success": True, "data": rec,
                                               "meta": None, "error": None}),
                              "application/json")

        # default registry index only — NOT /raw/<o>/<r>/<b>/mozhi-registry.json
        if path == "/mozhi-registry.json":
            try:
                with open(self._fixture("registry.json"), "rb") as f:
                    return self._send(200, f.read(), "application/json")
            except FileNotFoundError:
                return self._send(500, "{}", "application/json")

        if path.startswith("/gh/repos/"):
            parts = path[len("/gh/repos/"):].strip("/").split("/")
            # contents API (registry manifest fallback for private repos)
            # gh/repos/<o>/<r>/contents/<path...>?ref=<branch>
            if len(parts) >= 4 and parts[2] == "contents":
                owner, repo = parts[0], parts[1]
                if not self._private_ok(owner, repo):
                    return
                ref = ""
                for kv in self.path.split("?")[1].split("&") if "?" in self.path else []:
                    if kv.startswith("ref="):
                        ref = kv[4:]
                rel = "/".join(parts[3:])
                p = self._fixture(os.path.join("raw", owner, repo, ref or "HEAD", rel))
                if os.path.exists(p):
                    with open(p, "rb") as f:
                        return self._send(200, f.read(), "application/octet-stream")
                return self._send(404, '{"message": "Not Found"}', "application/json")
            # release asset by id/name (Accept: application/octet-stream)
            # path: gh/repos/<o>/<r>/releases/assets/<name-or-id>
            if len(parts) == 5 and parts[2] == "releases" and parts[3] == "assets":
                owner, repo = parts[0], parts[1]
                if not self._private_ok(owner, repo):
                    return
                name = parts[4]
                p = self._fixture(os.path.join("assets", name))
                if os.path.exists(p):
                    with open(p, "rb") as f:
                        return self._send(200, f.read(), "application/octet-stream")
                return self._send(404, "no asset", "text/plain")
            if len(parts) >= 4 and not self._private_ok(parts[0], parts[1]):
                return
            # <owner>/<repo>/releases/latest  or  <owner>/<repo>/releases/tags/<tag>
            if len(parts) == 4 and parts[2:4] == ["releases", "latest"]:
                owner, repo = parts[0], parts[1]
                fname = f"{owner}__{repo}__latest.json"
                p = self._fixture(os.path.join("releases", fname))
                if os.path.exists(p):
                    with open(p, "rb") as f:
                        return self._send(200, f.read(), "application/json")
                return self._send(404, '{"message": "Not Found"}', "application/json")
            if len(parts) == 5 and parts[2:4] == ["releases", "tags"]:
                owner, repo, tag = parts[0], parts[1], parts[4]
                fname = f"{owner}__{repo}__tag_{tag}.json"
                p = self._fixture(os.path.join("releases", fname))
                if os.path.exists(p):
                    with open(p, "rb") as f:
                        return self._send(200, f.read(), "application/json")
                # fall back to what a publish actually produced on this mock
                pub = self._fixture(os.path.join("published", f"{owner}__{repo}", "release.json"))
                if os.path.exists(pub):
                    with open(pub) as f:
                        state = json.load(f)
                    if state["release"].get("tag_name") == tag:
                        return self._send(200, json.dumps(state["release"]), "application/json")
                return self._send(404, '{"message": "Not Found"}', "application/json")
            return self._send(404, '{"message": "Not Found"}', "application/json")

        if path.startswith("/raw/"):
            rel = path[len("/raw/"):].strip("/")
            chunks = rel.split("/")
            if len(chunks) >= 3:
                owner, repo = chunks[0], chunks[1]
                if not self._private_ok(owner, repo):
                    return
                p = self._fixture(os.path.join("raw", *chunks))
                if os.path.exists(p):
                    with open(p, "rb") as f:
                        return self._send(200, f.read(), "text/plain")
                return self._send(404, "not found", "text/plain")
            return self._send(404, "not found", "text/plain")

        if path.startswith("/dl/"):
            rel = path[len("/dl/"):].strip("/")
            chunks = rel.split("/")
            # dl/<o>/<r>/releases/download/<tag>/<artifact>
            if len(chunks) == 6 and chunks[2:4] == ["releases", "download"]:
                owner, repo = chunks[0], chunks[1]
                if not self._private_ok(owner, repo):
                    return
                # per-slug overrides first (lets one fixture publish the
                # same artifact name with different sidecars per repo)
                p = self._fixture(os.path.join("assets", owner + "__" + repo, chunks[5]))
                if not os.path.exists(p):
                    p = self._fixture(os.path.join("assets", chunks[5]))
                if os.path.exists(p):
                    with open(p, "rb") as f:
                        return self._send(200, f.read(), "application/octet-stream")
                return self._send(404, "no asset", "text/plain")
            return self._send(404, "not found", "text/plain")

        if path.startswith("/assets/"):
            fname = path[len("/assets/"):]
            p = self._fixture(os.path.join("assets", fname))
            if os.path.exists(p):
                with open(p, "rb") as f:
                    return self._send(200, f.read(), "application/zip")
            # published uploads use the published__<owner>__<repo>__<name> form
            if fname.startswith("published__"):
                rest = fname[len("published__"):]
                chunks = rest.split("__", 1)
                if len(chunks) == 2:
                    owner, rest2 = chunks
                    nameparts = rest2.split("__", 1)
                    if len(nameparts) == 2:
                        repo, name = nameparts
                        pub = self._fixture(os.path.join("published", f"{owner}__{repo}", name))
                        if os.path.exists(pub):
                            with open(pub, "rb") as f:
                                return self._send(200, f.read(), "application/zip")
            return self._send(404, "no asset", "text/plain")

        if path.startswith("/libs/"):
            p = self._fixture(os.path.join("libs", path[len("/libs/"):]))
            if os.path.exists(p):
                with open(p, "rb") as f:
                    return self._send(200, f.read(), "text/plain")
            return self._send(404, "not found", "text/plain")

        return self._send(404, "not found", "text/plain")


if __name__ == "__main__":
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("mock server on 127.0.0.1:%d" % PORT, flush=True)
    srv.serve_forever()
