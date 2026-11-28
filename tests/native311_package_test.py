#!/usr/bin/env python3
"""Offline native npm/deb staging tests. No publication; global tests use a temporary isolated prefix."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('native_package', ROOT / 'scripts/native311_package.py')
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)
BIN = Path(os.environ.get('MOZHI_311_BIN', ROOT / 'target/release/mz')).resolve()
TARGET = {'x86_64': 'x86_64-unknown-linux-gnu', 'aarch64': 'aarch64-unknown-linux-gnu'}.get(platform.machine())


@unittest.skipUnless(TARGET and BIN.exists(), 'native Linux binary required')
class PackageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mozhi-native-package-')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.stage = self.root / 'package'

    def test_metadata_and_wrong_target_rejection(self):
        package.stage(BIN, TARGET, self.stage)
        m = json.loads((self.stage / 'package.json').read_text())
        self.assertEqual(m['bin'], {'mz': 'bin/mz', 'mozhi': 'bin/mz'})
        self.assertEqual(m['libc'], ['glibc'])
        self.assertNotIn('scripts', m)
        self.assertNotIn('engines', m)
        self.assertEqual((self.stage / 'bin/mz').read_bytes(), BIN.read_bytes())
        self.assertEqual((self.stage / 'bin/mz').stat().st_mode & 0o777, 0o755)
        with self.assertRaises(ValueError):
            package.stage(BIN, TARGET, self.stage)
        other = next(t for t in package.TARGETS if t != TARGET)
        with self.assertRaisesRegex(ValueError, 'architecture'):
            package.stage(BIN, other, self.root / 'wrong')

    @unittest.skipUnless(shutil.which('npm'), 'npm needed at installation time')
    def test_pack_dry_run_real_tarball_and_offline_install(self):
        self._pack_and_install()

    @unittest.skipUnless(shutil.which('npm'), 'npm needed at installation time')
    def test_primary_name_tarball_clean_install_and_offline_help(self):
        self._pack_and_install(primary=True)

    def _pack_and_install(self, primary=False):
        package.stage(BIN, TARGET, self.stage, primary=primary)
        cache = self.root / 'npm-cache'
        env = {**os.environ, 'npm_config_cache': str(cache), 'npm_config_update_notifier': 'false',
               'npm_config_registry': 'http://127.0.0.1:9'}
        def npm(*args):
            r = subprocess.run(['npm', *args], cwd=self.stage, env=env,
                               capture_output=True, text=True, timeout=45)
            self.assertEqual(r.returncode, 0, r.stderr)
            return r
        r = npm('pack', '--dry-run', '--json', '--ignore-scripts', '--offline')
        files = [p['path'] for p in json.loads(r.stdout)[0]['files']]
        self.assertIn('bin/mz', files)
        self.assertIn('docs/index.md', files)
        self.assertIn('docs/control-flow.md', files)
        self.assertEqual(json.loads((self.stage / 'package.json').read_text())['version'], '3.11.0')
        self.assertFalse(any(p.endswith(('.js', '.rs', '.c', '.sh')) for p in files))
        tar_name = json.loads(npm('pack', '--json', '--ignore-scripts', '--offline').stdout)[0]['filename']
        tar = self.stage / tar_name
        with tarfile.open(tar) as t:
            self.assertEqual(t.getmember('package/bin/mz').mode & 0o777, 0o755)
            self.assertEqual(t.extractfile('package/bin/mz').read(), BIN.read_bytes())
        prefix = self.root / 'prefix'
        npm('install', '--prefix', str(prefix), '--ignore-scripts', '--offline', '--no-audit', '--no-fund', str(tar))
        self.source = self.root / 'source.mz'
        self.source.write_text('echo(42)')
        for alias in ['mz', 'mozhi']:
            installed = prefix / 'node_modules/.bin' / alias
            self.assertEqual(installed.resolve().read_bytes()[:4], b'\x7fELF')
            r = subprocess.run([str(installed), 'run', str(self.source)], env={'PATH': ''}, capture_output=True, timeout=5)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout, b'42\n')
            def installed_run(*args):
                r = subprocess.run([str(installed), *map(str,args)], cwd=self.root,
                                   env={'PATH':''},capture_output=True,timeout=5)
                self.assertEqual(r.returncode,0,r.stderr)
                return r
            self.assertIn(b'3.11.0',installed_run('--version').stdout)
            self.assertIn(b'Usage:',installed_run('--help').stdout)
            for topic in ['language','compiler','runtime','jit','mzx','build','run','install','examples']:
                self.assertEqual(installed_run('help',topic).stdout,
                                 (self.stage/'docs'/f'{topic}.md').read_bytes())
            artifact = self.root / f'{alias}.mzx'
            installed_run('build',self.source,'-o',artifact)
            self.assertEqual(installed_run('run',artifact).stdout,b'42\n')
            # Bare project workflow from outside the source checkout.
            (self.root/'main.mz').write_text('echo(42)')
            installed_run('build')
            self.assertEqual(installed_run('run',self.root/'main.mzx').stdout,b'42\n')

        gp = self.root / 'global'
        npm('install', '--global', '--prefix', str(gp), '--ignore-scripts', '--offline',
            '--no-audit', '--no-fund', str(tar))
        for alias in ['mz', 'mozhi']:
            r = subprocess.run([str(gp / 'bin' / alias), '--version'],
                               env={'PATH': ''}, capture_output=True)
            self.assertEqual(r.returncode, 0, r.stderr)
        name = json.loads((self.stage / 'package.json').read_text())['name']
        npm('uninstall', '--global', '--prefix', str(gp), '--offline', '--ignore-scripts', name)
        self.assertFalse((gp / 'bin/mz').exists())
        # Lockfile-driven install from the offline local tarball.
        npm('ci', '--prefix', str(prefix), '--ignore-scripts', '--offline', '--no-audit', '--no-fund')
        r = subprocess.run([str(prefix / 'node_modules/.bin/mz'), '--version'], env={'PATH': ''}, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        # npm must refuse a mismatched native platform instead of linking wrong ELF.
        metadata_path = self.stage / 'package.json'
        metadata = json.loads(metadata_path.read_text())
        metadata['os'] = ['win32']
        metadata_path.write_text(json.dumps(metadata))
        unsupported = subprocess.run(['npm','install','--prefix',str(self.root/'unsupported'),
                                      '--offline','--ignore-scripts','--no-audit','--no-fund',str(self.stage)],
                                     env=env,capture_output=True,text=True,timeout=30)
        self.assertNotEqual(unsupported.returncode,0)
        self.assertIn('EBADPLATFORM',unsupported.stderr)
        # A missing native executable yields a broken link, not hidden JS execution.
        installed_binary = prefix / 'node_modules' / metadata['name'] / 'bin/mz'
        installed_binary.unlink()
        with self.assertRaises(FileNotFoundError):
            subprocess.run([str(prefix/'node_modules/.bin/mz'),'--version'],
                           env={'PATH':''},capture_output=True,timeout=5)

    def test_primary_native_candidate_has_exact_version_and_release_guard(self):
        package.stage(BIN,TARGET,self.stage,primary=True)
        m=json.loads((self.stage/'package.json').read_text())
        self.assertEqual(m['name'],'@crossberryweb/mozhi')
        self.assertEqual(m['version'],'3.11.0')
        self.assertTrue(m['private'])  # cannot accidentally publish incomplete release
        self.assertEqual(m['cpu'],['x64'] if platform.machine()=='x86_64' else ['arm64'])
        self.assertEqual(m['bin']['mz'],'bin/mz')
        self.assertFalse((self.stage/'bin/mozhi.js').exists())
        self.assertTrue((self.stage/'docs/index.md').is_file())

    @unittest.skipUnless(shutil.which('dpkg-deb'), 'dpkg-deb unavailable')
    def test_deb_extract_and_node_free_execution(self):
        package.stage(BIN, TARGET, self.stage, make_deb=True)
        deb = next(self.stage.glob('*.deb'))
        dest = self.root / 'unpacked'
        subprocess.run(['dpkg-deb', '-x', str(deb), str(dest)], check=True, capture_output=True)
        self.assertEqual((dest / 'usr/bin/mozhi').resolve(), (dest / 'usr/bin/mz').resolve())
        r = subprocess.run([str(dest / 'usr/bin/mz'), '--version'], env={'PATH': ''}, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(b'experimental native', r.stdout)

    def test_checksums_and_honest_sbom_scope(self):
        package.stage(BIN, TARGET, self.stage)
        digest = hashlib.sha256(BIN.read_bytes()).hexdigest()
        self.assertEqual((self.stage / 'checksums-sha256.txt').read_text(), f'{digest}  bin/mz\n')
        b = json.loads((self.stage / 'sbom.cdx.json').read_text())
        self.assertEqual(b['compositions'][0]['aggregate'], 'incomplete')
        self.assertEqual(len(b['components']), 7)


if __name__ == '__main__':
    unittest.main(verbosity=2)
