#!/usr/bin/env python3
"""Offline npm assembly checks. Uses dummy local assets, never real releases."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent


class NpmPackageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mozhi-npm-package-')
        self.root = Path(self.tmp.name)
        shutil.copytree(ROOT / 'npm', self.root / 'npm', ignore=shutil.ignore_patterns('dist', 'node_modules'))
        shutil.copyfile(ROOT / 'LICENSE', self.root / 'LICENSE')
        self.version = json.loads((self.root / 'npm/package.json').read_text())['version']
        self.assets = self.root / 'assets'; self.assets.mkdir()
        for arch in ('x86_64', 'arm64'):
            (self.assets / ('mozhi-interpreter-linux-' + arch)).write_bytes(('dummy-' + arch).encode())
        self.env = dict(os.environ, MOZHI_BINARY_DIR=str(self.assets))
        self.out = self.root / 'npm/dist' / ('crossberryweb-mozhi-' + self.version + '.tgz')

    def tearDown(self):
        self.tmp.cleanup()

    def build(self, version=None, ok=True, env=None):
        args = ['bash', str(self.root / 'npm/build-package.sh')]
        if version is not None:
            args.append(version)
        r = subprocess.run(args, env=env or self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        return r

    def test_default_version_and_nested_assets(self):
        self.build()
        with tarfile.open(self.out) as t:
            names = t.getnames()
            for name in ['package/lib/app-template/public/icon.png', 'package/lib/app-template/views/index.html',
                         'package/lib/nxmirror.js', 'package/lib/tar.js']:
                self.assertIn(name, names)
            self.assertFalse(any('.npmrc' in n or '/dist/' in n for n in names))
            self.assertEqual(json.load(t.extractfile('package/package.json'))['version'], self.version)
            sums = t.extractfile('package/checksums-sha256.txt').read().decode()
            for arch in ('x86_64', 'arm64'):
                data = t.extractfile('package/bin/mozhi-linux-' + arch).read()
                self.assertIn(hashlib.sha256(data).hexdigest() + '  bin/mozhi-linux-' + arch, sums)

    def test_wrong_requested_version_fails(self):
        self.assertIn('version mismatch', self.build('v0.0.0', ok=False).stderr)
        self.assertFalse(self.out.exists())

    def test_missing_architecture_does_not_fall_back_to_old_release(self):
        (self.assets / 'mozhi-interpreter-linux-arm64').unlink()
        self.assertIn('missing local binary', self.build(ok=False).stderr)
        self.assertFalse(self.out.exists())

    def test_remote_checksum_is_required_and_must_match(self):
        mockbin = self.root / 'mockbin'; mockbin.mkdir()
        curl = mockbin / 'curl'
        curl.write_text('#!/usr/bin/env python3\nimport os,sys\nfrom pathlib import Path\n'
                        'out=Path(sys.argv[sys.argv.index("-o")+1])\n'
                        'url=next(a for a in sys.argv if a.startswith("https:"))\n'
                        'out.write_bytes(os.environ["MOCK_CHECKSUM"].encode() if url.endswith("checksums-sha256.txt") else b"binary")\n')
        curl.chmod(0o755)
        env = dict(self.env, PATH=str(mockbin) + os.pathsep + os.environ['PATH'])
        env.pop('MOZHI_BINARY_DIR', None)
        for checksum in ('', '0' * 64 + '  mozhi-interpreter-linux-x86_64\n'):
            env['MOCK_CHECKSUM'] = checksum
            self.build(ok=False, env=env)
            self.assertFalse(self.out.exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
