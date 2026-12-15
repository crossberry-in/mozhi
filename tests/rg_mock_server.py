#!/usr/bin/env python3
"""Mock GitHub raw/API endpoints for the registry manager tests (rg_test.sh).

Endpoints (all under one port, chosen by rg_test.sh):
  /raw/<owner>/<repo>/<branch>/<path>   raw.githubusercontent.com stand-in
      - owner=priv  -> 404 unless Authorization: Bearer goodtoken (private repo)
      - /raw/ok/mzpkg/main/mozhi-registry.json     good manifest (2 packages)
      - /raw/ok/mzpkg/main/pkgs/random.mz          relative package file
      - /raw/priv/mzpkg/main/...                   private manifest + package
      - /raw/bad/mzpkg/main/mozhi-registry.json    corrupt + schema-broken manifests
  /api/repos/<owner>/<repo>/contents/<path>?ref=<branch>
      GitHub contents API stand-in (application/vnd.github.raw), private
      repos require the token here.
  /url/mozhi-registry.json   plain-URL registry manifest (rg add https://.../url)
  /url/dead                  URL registry whose manifest 404s
  /url/corrupt               URL registry with invalid JSON

Never logs or echoes tokens.
"""
import http.server
import json
import re
import sys

TOKEN = "goodtoken"

GOOD_MANIFEST = {
    "registry": "mzpkg",
    "version": "1.0.0",
    "updated": "2026-12-15",
    "packages": [
        {
            "name": "Random",
            "version": "1.0.0",
            "description": "demo random helpers",
            "source": "pkgs/random.mz",
        },
        {
            "name": "hello",
            "version": "1.0.0",
            "description": "demo relative package",
            "source": "pkgs/hello.mz",
            "import_as": "hello",
        },
    ],
}

# distinct package set for the plain-URL registry so it never shadows the
# other fixtures when cached metadata is used offline
URL_MANIFEST = {
    "registry": "urldemo",
    "version": "1.0.0",
    "packages": [
        {
            "name": "urlpkg",
            "version": "1.0.0",
            "description": "demo package on a plain URL registry",
            "source": "pkgs/urlpkg.mz",
        },
    ],
}

PKG_FILE = ("# random demo package v1.0.0 — served registry-relative\n"
            "fn version() {\n    return \"1.0.0\"\n}\n")
HELLO_FILE = ("# hello demo package v1.0.0 — served registry-relative\n"
              "fn version() {\n    return \"1.0.0\"\n}\n")
URLPKG_FILE = ("# urlpkg demo package v1.0.0 — served from a URL registry\n"
               "fn version() {\n    return \"1.0.0\"\n}\n")

# corrupt manifest payloads for RG2002 / RG2003 tests
CORRUPT_JSON = '{"registry": "bad", "packages": [ {"name": "x", '
SCHEMA_NO_PACKAGES = '{"registry": "bad", "stuff": []}'
SCHEMA_BAD_ENTRY = json.dumps({
    "registry": "bad",
    "packages": [
        {"version": "1.0.0", "description": "no name here"},
    ],
})
SCHEMA_DUP = json.dumps({
    "registry": "bad",
    "packages": [
        {"name": "dup", "version": "1.0.0", "source": "pkgs/a.mz"},
        {"name": "dup", "version": "2.0.0", "source": "pkgs/b.mz"},
    ],
})

# --------------------------------------------------------------------------- #
# Release stand-ins (rg_native_test.sh): offline release-tag installs through
# the same <name>.mz.pkg.zip + checksums-sha256.txt shape GitHub releases use.
# Built in memory at import time; deflate AND stored (method 0) variants so
# both ZIP extraction paths are exercised.
# --------------------------------------------------------------------------- #
import hashlib
import io
import zipfile

MOD_TOML = ('[package]\n'
            'name = "ZipPkg"\n'
            'version = "1.0.0"\n'
            'description = "release zip demo package"\n'
            '\n'
            'entry = "src/mod.mz"\n')
MOD_MZ = 'fn version() {\n    return "1.0.0"\n}\n'


def _pkg_zip(top, method):
    buf = io.BytesIO()
    comp = zipfile.ZIP_DEFLATED if method else zipfile.ZIP_STORED
    with zipfile.ZipFile(buf, "w", comp) as z:
        z.writestr(top + "/mozhi.toml",
                   '[package]\nname = "' + top + '"\nversion = "1.0.0"\n'
                   'description = "release zip demo package"\n\nentry = "src/mod.mz"\n')
        z.writestr(top + "/src/mod.mz", MOD_MZ)
    return buf.getvalue()


ZIP_DEFL_BYTES = _pkg_zip("ZipPkg", True)
ZIP_STORED_BYTES = _pkg_zip("ZipStored", False)
ZIP_DEFL_SHA = hashlib.sha256(ZIP_DEFL_BYTES).hexdigest()
ZIP_STORED_SHA = hashlib.sha256(ZIP_STORED_BYTES).hexdigest()


def _release_assets(asset_name, asset_id, sum_id):
    """(name, asset_id) pairs + a checksums asset; sum_id=None omits it"""
    assets = [(asset_name, asset_id)]
    if sum_id is not None:
        assets.append(("checksums-sha256.txt", sum_id))
    return assets


RELEASES = {
    # (owner, repo, tag) -> [(asset_name, asset_id, checksum_asset_id_or_None)]
    ("rel", "mzpkg", "v1.0.0"):
        _release_assets("ZipPkg.mz.pkg.zip", 1001, 1002),
    ("rel", "mzpkg", "v0.9.0"):
        _release_assets("ZipStored.mz.pkg.zip", 1003, 1004),
    ("badsum", "mzpkg", "v1.0.0"):
        _release_assets("ZipPkg.mz.pkg.zip", 1001, 1005),
    ("noasset", "mzpkg", "v1.0.0"):
        [],
}

# asset id -> bytes (1001/1003 zips; 1002/1004/1005 checksums files)
ASSET_BODIES = {
    1001: ZIP_DEFL_BYTES,
    1003: ZIP_STORED_BYTES,
    1002: (ZIP_DEFL_SHA + "  ZipPkg.mz.pkg.zip\n").encode(),
    1004: (ZIP_STORED_SHA + "  ZipStored.mz.pkg.zip\n").encode(),
    1005: (("0" * 64) + "  ZipPkg.mz.pkg.zip\n").encode(),
}

# manifest whose entries are release-tag packages (repo + tag) — served at
# /url/rel/mozhi-registry.json; BadPkg/NoPkg exercise the failure paths
RELEASE_MANIFEST = {
    "registry": "relpkg",
    "version": "1.0.0",
    "packages": [
        {
            "name": "ZipPkg",
            "version": "1.0.0",
            "description": "release-tag demo package",
            "repo": "rel/mzpkg",
            "tag": "v1.0.0",
        },
        {
            "name": "ZipStored",
            "version": "0.9.0",
            "description": "stored-zip (method 0) release demo",
            "repo": "rel/mzpkg",
            "tag": "v0.9.0",
        },
        {
            "name": "BadPkg",
            "version": "1.0.0",
            "description": "release whose checksum does not match",
            "repo": "badsum/mzpkg",
            "tag": "v1.0.0",
        },
        {
            "name": "NoPkg",
            "version": "1.0.0",
            "description": "release with no .mz.pkg.zip asset",
            "repo": "noasset/mzpkg",
            "tag": "v1.0.0",
        },
    ],
}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # silence request logs (tokens never logged)
        pass

    def _authed(self):
        h = self.headers.get("Authorization", "")
        return h == "Bearer " + TOKEN

    def _send(self, code, body=b"", ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if body:
            self.wfile.write(body)

    def do_GET(self):
        path = self.path.split("?")[0]
        query = self.path.split("?")[1] if "?" in self.path else ""

        # plain URL registries
        if path == "/url/mozhi-registry.json":
            return self._send(200, json.dumps(URL_MANIFEST).encode())
        if path == "/url/rel/mozhi-registry.json":
            return self._send(200, json.dumps(RELEASE_MANIFEST).encode())
        if path == "/url/pkgs/urlpkg.mz":
            return self._send(200, URLPKG_FILE.encode(), "text/plain")
        if path == "/url/dead/mozhi-registry.json":
            return self._send(404)
        if path == "/url/corrupt/mozhi-registry.json":
            return self._send(200, CORRUPT_JSON.encode())
        if path == "/url/pkgs/random.mz":
            return self._send(200, PKG_FILE.encode(), "text/plain")

        # raw stand-in: /raw/<owner>/<repo>/<branch>/<rel>
        m = re.fullmatch(r"/raw/([^/]+)/([^/]+)/([^/]+)/(.+)", path)
        if m:
            owner, repo, branch, rel = m.groups()
            if owner == "priv" and not self._authed():
                return self._send(404)  # private repo: anonymous raw is 404
            if owner == "bad" and rel == "mozhi-registry.json":
                return self._send(200, SCHEMA_NO_PACKAGES.encode())
            if owner == "bad" and rel == "bad-json.json":
                return self._send(200, CORRUPT_JSON.encode())
            key = (owner, rel)
            if key == ("ok", "mozhi-registry.json"):
                return self._send(200, json.dumps(GOOD_MANIFEST).encode())
            if key == ("ok", "pkgs/random.mz"):
                return self._send(200, PKG_FILE.encode(), "text/plain")
            if key == ("ok", "pkgs/hello.mz"):
                return self._send(200, HELLO_FILE.encode(), "text/plain")
            if key == ("rel", "mozhi-registry.json"):
                return self._send(200, json.dumps(RELEASE_MANIFEST).encode())
            if key == ("priv", "mozhi-registry.json") and self._authed():
                return self._send(200, json.dumps(GOOD_MANIFEST).encode())
            if key == ("priv", "pkgs/hello.mz") and self._authed():
                return self._send(200, HELLO_FILE.encode(), "text/plain")
            if key == ("dup", "mozhi-registry.json"):
                return self._send(200, SCHEMA_DUP.encode())
            if key == ("badentry", "mozhi-registry.json"):
                return self._send(200, SCHEMA_BAD_ENTRY.encode())
            return self._send(404)

        # contents API stand-in: /api/repos/<o>/<r>/contents/<path>
        m = re.fullmatch(r"/api/repos/([^/]+)/([^/]+)/contents/(.+)", path)
        if m:
            owner, repo, rel = m.groups()
            if owner == "priv" and not self._authed():
                return self._send(404)
            key = (owner, rel)
            if key == ("ok", "mozhi-registry.json"):
                return self._send(200, json.dumps(GOOD_MANIFEST).encode())
            if key == ("priv", "mozhi-registry.json") and self._authed():
                return self._send(200, json.dumps(GOOD_MANIFEST).encode())
            if key == ("priv", "pkgs/hello.mz") and self._authed():
                return self._send(200, HELLO_FILE.encode(), "text/plain")
            return self._send(404)

        # release stand-ins: /api/repos/<o>/<r>/releases/tags/<tag> and
        # /api/repos/rel-mirror/mzpkg/releases/assets/<id>
        m = re.fullmatch(r"/api/repos/([^/]+)/([^/]+)/releases/tags/([^/]+)", path)
        if m:
            owner, repo, tag = m.groups()
            if owner == "priv" and not self._authed():
                return self._send(404)  # private release: anonymous is 404
            key = (owner, repo, tag)
            spec = RELEASES.get(key)
            if spec is None:
                return self._send(404)
            host = self.headers.get("Host", "127.0.0.1")
            assets = []
            for name, aid in spec:
                assets.append({
                    "name": name,
                    "url": "http://" + host + "/api/repos/rel-mirror/mzpkg/releases/assets/"
                           + str(aid),
                })
            return self._send(200, json.dumps({"tag_name": tag, "assets": assets}).encode())

        m = re.fullmatch(r"/api/repos/rel-mirror/mzpkg/releases/assets/(\d+)", path)
        if m:
            body = ASSET_BODIES.get(int(m.group(1)))
            if body is None:
                return self._send(404)
            return self._send(200, body, "application/octet-stream")

        self._send(404)


if __name__ == "__main__":
    port = int(sys.argv[1])
    http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
