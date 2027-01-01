#!/usr/bin/env python3
"""C/C++ ABI and local TLS regression checks; no external network requests.

Build the interpreter with TLS first. Requires cc, c++, openssl and Python 3.
MOZHI_BIN selects a native-enabled interpreter; the Rust mz is a different CLI.
"""
import http.server
import os
from pathlib import Path
import shlex
import shutil
import ssl
import subprocess
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()


class MigrationTests(unittest.TestCase):
    def test_owned_translation_units_are_cpp_and_vendor_is_c(self):
        self.assertFalse(list((ROOT / 'interpreter/src').rglob('*.c')))
        self.assertEqual(len(list((ROOT / 'interpreter/src').rglob('*.cpp'))), 39)  # 31 src/ + 8 modules/ (tracks owned C++ translation units; mz_ttyui/mz_watch additions and mz_regcfg.cpp raised it from the stale 37)
        self.assertEqual(len(list((ROOT / 'interpreter/vendor/sha-rfc6234').glob('*.c'))), 6)

    def test_c_and_cpp_headers_layout_and_linkage(self):
        headers = sorted((ROOT / 'interpreter/include').glob('*.h'))
        source = '\n'.join('#include "' + p.name + '"' for p in headers)
        source += '''
#include <stddef.h>
#include <stdio.h>
int main(void) {
    MzPkgInfo info = {0};
    mz_pkg_info_free(&info);
    printf("%zu %zu %zu %zu\\n", sizeof(Object), offsetof(Object, as),
           sizeof(MzPkgInfo), sizeof(NativeDef));
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='mozhi-cpp-abi-') as tmp:
            root = Path(tmp)
            obj = root / 'resolver.o'
            include = '-I' + str(ROOT / 'interpreter/include')
            subprocess.run(shlex.split(os.environ.get('CXX', 'c++')) + [
                '-std=c++17', '-pedantic-errors', include, '-c',
                str(ROOT / 'interpreter/src/mz_pkg.cpp'), '-o', str(obj)], check=True)
            results = []
            for lang, compiler, standard in [('c', os.environ.get('CC', 'cc'), 'c11'),
                                              ('cpp', os.environ.get('CXX', 'c++'), 'c++17')]:
                client = root / ('client.' + lang)
                client.write_text(source)
                output = root / ('client-' + lang)
                subprocess.run(shlex.split(compiler) + ['-std=' + standard,
                    '-pedantic-errors', include, str(client), str(obj), '-o', str(output)], check=True)
                results.append(subprocess.check_output([str(output)]))
            self.assertEqual(results[0], results[1])


@unittest.skipUnless(BIN.is_file() and shutil.which('openssl'), 'build interpreter and install openssl')
class LocalTlsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix='mozhi-cpp-tls-')
        cls.root = Path(cls.tmp.name)
        cls.cert = cls.root / 'cert.pem'
        key = cls.root / 'key.pem'
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
            '-keyout', str(key), '-out', str(cls.cert), '-days', '1',
            '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost'],
            check=True, capture_output=True)
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(200)
                self.send_header('Content-Length', '2')
                self.end_headers()
                self.wfile.write(b'ok')
            def log_message(self, *_args):
                pass
        cls.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(str(cls.cert), str(key))
        cls.server.socket = context.wrap_socket(cls.server.socket, server_side=True)
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.thread.join(timeout=3)
        cls.tmp.cleanup()

    def request(self, host, trusted):
        source = self.root / 'request.mz'
        source.write_text('import http\nlet r = http.request({ url: "https://' + host + ':' +
                          str(self.server.server_port) + '/", timeout: 3 })\nprint(r.ok)\nprint(r.status)\n')
        env = dict(os.environ, MOZHI_NO_AI='1', SSL_CERT_FILE=str(self.cert if trusted else self.root/'absent.pem'),
                   SSL_CERT_DIR=str(self.root/'empty-certs'))
        result = subprocess.run([str(BIN), str(source)], cwd=self.root, env=env,
                                capture_output=True, timeout=10, check=True)
        return result.stdout

    def test_trusted_local_certificate(self):
        self.assertEqual(self.request('localhost', True), b'true\n200\n')

    def test_untrusted_certificate_rejected(self):
        self.assertEqual(self.request('localhost', False), b'false\n0\n')

    def test_hostname_mismatch_rejected(self):
        self.assertEqual(self.request('127.0.0.1', True), b'false\n0\n')


if __name__ == '__main__':
    unittest.main(verbosity=2)
