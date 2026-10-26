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

    def do_GET(self):
        path = self.path.split("?")[0]

        if path.endswith("/mozhi-registry.json"):
            try:
                with open(self._fixture("registry.json"), "rb") as f:
                    return self._send(200, f.read(), "application/json")
            except FileNotFoundError:
                return self._send(500, "{}", "application/json")

        if path.startswith("/gh/repos/"):
            parts = path[len("/gh/repos/"):].strip("/").split("/")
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
                return self._send(404, '{"message": "Not Found"}', "application/json")
            return self._send(404, '{"message": "Not Found"}', "application/json")

        if path.startswith("/assets/"):
            p = self._fixture(os.path.join("assets", path[len("/assets/"):]))
            if os.path.exists(p):
                with open(p, "rb") as f:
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
