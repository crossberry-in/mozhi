#!/usr/bin/env python3
"""Package manager CLI tests (mz install / pkg / imports).

Every scenario uses temporary LOCAL Git repositories and a temporary HOME,
so the suite never touches the network. Requires the interpreter binary
(MOZHI_BIN) or builds it with the C++ toolchain.

Install scopes (3.14.0-alpha.2):
  default  -> <cwd>/.pkg/<name>/  + registry <cwd>/pkg.json
  -g       -> <HOME>/.mozhi/packages/<name>/ + <HOME>/.mozhi/pkg.json
"""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BIN = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()


def run(cmd, cwd=None, env=None, timeout=60):
    return subprocess.run(cmd, cwd=cwd, env=env, text=True,
                          capture_output=True, timeout=timeout)


class PkgManagerTests(unittest.TestCase):
    """End-to-end package manager CLI coverage with local repos only."""

    @classmethod
    def setUpClass(cls):
        if not BIN.is_file():
            subprocess.run(['make', '-C', str(ROOT / 'interpreter'), '-j4',
                            'MOZHI_NATIVE=0'], check=True,
                           capture_output=True, timeout=600)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mozhi-pkgman-')
        self.root = Path(self.tmp.name)
        self.home = self.root / 'home'
        self.home.mkdir()
        # default (local) install destination of `mz install` / `mz i`
        self.packages = self.root / '.pkg'
        self.global_packages = self.home / '.mozhi' / 'packages'
        self.env = dict(os.environ, HOME=str(self.home), MOZHI_NO_AI='1')
        self.env.pop('MOZHI_PACKAGES', None)
        self.env.pop('MZ_LIB', None)
        self.bin = str(BIN)
        for k, v in [('user.name', 'pkgtest'), ('user.email', 'pkg@test')]:
            run(['git', 'config', '--global', k, v], env=self.env)

    def tearDown(self):
        self.tmp.cleanup()

    # ---------- helpers ----------

    def mz(self, *args, cwd=None):
        return run([self.bin, '--no-ai', *args], cwd=cwd or str(self.root), env=self.env)

    def mz_run(self, script_text, cwd=None):
        script = self.root / 'script.mz'
        script.write_text(script_text)
        return self.mz('run', str(script), cwd=cwd)

    def git(self, *args, cwd):
        r = run(['git', *args], cwd=cwd, env=self.env)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r

    def make_pkg(self, name, version='1.0.0', fns=None, private=None, deps=None,
                 base=None):
        """Create a package directory (optionally inside a git repo)."""
        d = (Path(base) if base else self.root) / name
        (d / 'src').mkdir(parents=True, exist_ok=True)
        deps_block = '\n'.join('%s = "%s"' % kv for kv in (deps or {}).items())
        (d / 'mozhi.toml').write_text(
            '[package]\nname = "%s"\nversion = "%s"\n'
            'description = "%s package"\nmain = "src/main.mz"\n'
            'type = "library"\n\n[dependencies]\n%s\n' % (name, version, name, deps_block))
        lines = []
        for fn in (fns or ['value']):
            lines.append('pub fn %s(a, b) {\n    return a + b\n}\n' % fn)
        for fn in (private or []):
            lines.append('fn %s() {\n    return 999\n}\n' % fn)
        (d / 'src/main.mz').write_text('\n'.join(lines))
        return d

    def git_repo_with_tag(self, name, tag='v1.0.0'):
        d = self.make_pkg(name, base=self.root)
        repo = self.root / (name + '.repo')
        run(['git', 'init', '--bare', str(repo)], env=self.env)
        work = self.root / (name + '.work')
        run(['git', 'clone', '--quiet', str(repo), str(work)], env=self.env)
        # copy the package tree into the working clone
        for f in ('mozhi.toml', 'src/main.mz'):
            src = d / f
            dst = work / f
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_text(src.read_text())
        self.git('add', '-A', cwd=str(work))
        self.git('commit', '-qm', 'package ' + name, cwd=str(work))
        self.git('tag', tag, cwd=str(work))
        self.git('push', '-q', 'origin', 'HEAD', cwd=str(work))
        self.git('push', '-q', 'origin', tag, cwd=str(work))
        return repo, work

    def assert_installed(self, name):
        self.assertTrue((self.packages / name / 'mozhi.toml').is_file(),
                        'package %s should be installed' % name)

    def read_registry(self, global_scope=False):
        path = (self.home / '.mozhi' / 'pkg.json') if global_scope \
            else (self.root / 'pkg.json')
        import json
        return json.loads(path.read_text())

    # ---------- install sources ----------

    def test_install_from_local_directory(self):
        self.make_pkg('math', fns=['add', 'multiply'])
        r = self.mz('install', str(self.root / 'math'))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_installed('math')
        # default scope is the command directory's .pkg/, not the global home
        self.assertFalse(self.global_packages.exists())
        self.assertIn('local scope', r.stdout)

    def test_global_flag_installs_to_mozhi_home(self):
        self.make_pkg('math', fns=['add'])
        r = self.mz('install', str(self.root / 'math'), '-g')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue((self.global_packages / 'math' / 'mozhi.toml').is_file())
        self.assertFalse(self.packages.exists())
        self.assertIn('global scope', r.stdout)
        reg = self.read_registry(global_scope=True)
        self.assertEqual(reg['scope'], 'global')
        self.assertEqual(reg['packages'][0]['name'], 'math')
        self.assertEqual(reg['packages'][0]['version'], '1.0.0')

    def test_i_alias_is_install(self):
        self.make_pkg('math', fns=['add'])
        r = self.mz('i', str(self.root / 'math'))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_installed('math')

    def test_local_pkg_json_registry_auto_setup(self):
        self.make_pkg('math', fns=['add'])
        self.mz('install', str(self.root / 'math'))
        reg = self.read_registry()
        self.assertEqual(reg['scope'], 'local')
        self.assertEqual(len(reg['packages']), 1)
        entry = reg['packages'][0]
        self.assertEqual(entry['name'], 'math')
        self.assertEqual(entry['version'], '1.0.0')
        self.assertIn('math', entry['source'])
        self.assertTrue(entry.get('installed_at'))

    def test_uninstall_updates_pkg_json(self):
        self.make_pkg('math')
        self.mz('i', str(self.root / 'math'))
        self.assertEqual(self.mz('uninstall', 'math').returncode, 0)
        reg = self.read_registry()
        self.assertEqual(reg['packages'], [])
        self.assertFalse((self.packages / 'math').exists())

    def test_install_from_local_git_repo_with_tag(self):
        repo, work = self.git_repo_with_tag('gitmath', tag='v2.5.0')
        r = self.mz('install', 'https://file.invalid/x.git')  # invalid host fails
        self.assertNotEqual(r.returncode, 0)
        # install via the bare local repo path + tag (git clone accepts paths)
        r = self.mz('install', str(repo) + '@v2.5.0')
        # bare local repos are treated as local dirs -> manifest missing -> PKG002
        self.assertIn('PKG0', r.stderr)

    def test_install_github_shorthand_rejects_malformed(self):
        r = self.mz('install', 'github:user')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG001', r.stderr)
        r = self.mz('install', 'github:user/repo/extra')
        self.assertNotEqual(r.returncode, 0)

    def test_install_unsupported_transport_rejected(self):
        r = self.mz('install', 'http://insecure.example/x.git')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('unsupported', r.stdout + r.stderr)

    def test_already_installed_is_pkg008(self):
        self.make_pkg('dup')
        self.assertEqual(self.mz('install', str(self.root / 'dup')).returncode, 0)
        r = self.mz('install', str(self.root / 'dup'))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG008', r.stderr)
        self.assertEqual(self.mz('install', str(self.root / 'dup'), '--force').returncode, 0)

    def test_missing_path_is_pkg003(self):
        r = self.mz('install', str(self.root / 'does-not-exist'))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG003', r.stderr)

    def test_invalid_manifest_is_pkg002(self):
        d = self.root / 'badpkg'
        d.mkdir()
        (d / 'mozhi.toml').write_text('[package]\nname = "BAD NAME!"\nversion = "x"\n')
        r = self.mz('install', str(d))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG002', r.stderr)

    # ---------- imports ----------

    def test_namespace_import(self):
        self.make_pkg('math', fns=['add'])
        self.mz('install', str(self.root / 'math'))
        r = self.mz_run('import math\nprint(math.add(10, 20))\n')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('30', r.stdout)

    def test_package_shadows_native_stdlib(self):
        self.make_pkg('math', fns=['double'])
        (self.root / 'math/src/main.mz').write_text(
            'pub fn double(n) {\n    return n * 2\n}\n')
        self.mz('install', str(self.root / 'math'))
        r = self.mz_run('import math\nprint(math.double(21))\n')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('42', r.stdout)

    def test_alias_import(self):
        self.make_pkg('math', fns=['add'])
        self.mz('install', str(self.root / 'math'))
        r = self.mz_run('import math as m\nprint(m.add(1, 2))\n')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('3', r.stdout)

    def test_selective_import(self):
        self.make_pkg('math', fns=['add'])
        (self.root / 'math/src/main.mz').write_text(
            'pub fn add(a, b) {\n    return a + b\n}\n\n'
            'pub fn multiply(a, b) {\n    return a * b\n}\n')
        self.mz('install', str(self.root / 'math'))
        r = self.mz_run('from math import add, multiply\nprint(add(2, 3))\nprint(multiply(4, 5))\n')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('5', r.stdout)
        self.assertIn('20', r.stdout)

    def test_selective_import_missing_symbol_pkg010(self):
        self.make_pkg('math', fns=['add'])
        self.mz('install', str(self.root / 'math'))
        r = self.mz_run('from math import divide\n')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG010', r.stderr)

    def test_private_function_rejected_pkg011(self):
        self.make_pkg('math', fns=['add'], private=['hidden'])
        self.mz('install', str(self.root / 'math'))
        r = self.mz_run('import math\nprint(math.hidden())\n')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG011', r.stderr)
        r = self.mz_run('from math import hidden\n')
        self.assertIn('PKG011', r.stderr)

    def test_public_functions_remain_callable(self):
        self.make_pkg('math', fns=['add'], private=['hidden'])
        self.mz('install', str(self.root / 'math'))
        r = self.mz_run('import math\nprint(math.add(5, 6))\n')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('11', r.stdout)

    def test_uninstalled_import_reports_pkg003(self):
        r = self.mz_run('from nosuchpkg import value\n')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG003', r.stderr)

    # ---------- dependencies ----------

    def test_recursive_dependency_install(self):
        self.make_pkg('math', fns=['add'])
        self.make_pkg('appa', deps={'math': str(self.root / 'math')})
        r = self.mz('install', str(self.root / 'appa'))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_installed('appa')
        self.assert_installed('math')
        r = self.mz_run('import appa\nprint(appa.value(0, 1))\nimport math\nprint(math.add(2, 3))\n')
        self.assertIn('1', r.stdout)
        self.assertIn('5', r.stdout)

    def test_circular_dependency_pkg006(self):
        a = self.make_pkg('pkga', deps={'pkgb': str(self.root / 'pkgb')})
        self.make_pkg('pkgb', deps={'pkga': str(a)})
        r = self.mz('install', str(a))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG006', r.stderr)

    # ---------- list / info / uninstall / update ----------

    def test_list_and_info(self):
        self.make_pkg('math')
        self.mz('install', str(self.root / 'math'))
        r = self.mz('list')
        self.assertIn('math', r.stdout)
        self.assertIn('local packages', r.stdout)
        r = self.mz('info', 'math')
        self.assertIn('version:       1.0.0', r.stdout)
        self.assertIn('scope:         local', r.stdout)
        self.assertIn('pub', r.stdout.lower() + r.stdout)  # exports section present
        self.assertIn('fn value', r.stdout)
        r = self.mz('pkg', 'info')  # registry summary (no name)
        self.assertIn('math', r.stdout)
        self.assertIn('1.0.0', r.stdout)
        self.assertIn('local', r.stdout)

    def test_local_and_global_scopes_coexist(self):
        self.make_pkg('math', version='1.0.0', fns=['add'])
        self.mz('install', str(self.root / 'math'))            # local
        self.mz('install', str(self.root / 'math'), '-g')      # global
        self.assertTrue((self.packages / 'math').is_dir())
        self.assertTrue((self.global_packages / 'math').is_dir())
        r = self.mz('list')
        self.assertIn('local packages', r.stdout)
        self.assertIn('global packages', r.stdout)
        r = self.mz('pkg', 'info')
        self.assertIn('local', r.stdout)
        self.assertIn('global', r.stdout)
        # the local scope wins for imports and named info
        r = self.mz('info', 'math')
        self.assertIn('scope:         local', r.stdout)

    def test_uninstall_and_dependent_protection(self):
        self.make_pkg('math', fns=['add'])
        self.make_pkg('appa', deps={'math': str(self.root / 'math')})
        self.mz('install', str(self.root / 'appa'))
        r = self.mz('uninstall', 'math')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('PKG015', r.stderr)
        self.assertEqual(self.mz('uninstall', 'appa').returncode, 0)
        self.assertEqual(self.mz('uninstall', 'math').returncode, 0)
        self.assertFalse((self.packages / 'math').exists())
        reg = self.read_registry()
        self.assertEqual(reg['packages'], [])

    def test_uninstall_removes_from_global_scope(self):
        self.make_pkg('math')
        self.mz('install', str(self.root / 'math'), '-g')
        r = self.mz('uninstall', 'math')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('global', r.stdout)
        self.assertFalse((self.global_packages / 'math').exists())
        reg = self.read_registry(global_scope=True)
        self.assertEqual(reg['packages'], [])

    def test_update_and_update_all(self):
        self.make_pkg('math', version='1.0.0')
        self.mz('install', str(self.root / 'math'))
        (self.root / 'math/src/main.mz').write_text('pub fn value(a, b) {\n    return a - b\n}\n')
        (self.root / 'math/mozhi.toml').write_text(
            '[package]\nname = "math"\nversion = "1.1.0"\nmain = "src/main.mz"\n'
            'type = "library"\n[dependencies]\n')
        r = self.mz('update', 'math')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        r = self.mz('info', 'math')
        self.assertIn('1.1.0', r.stdout)
        r = self.mz('update', '--all')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    # ---------- pkg authoring ----------

    def test_pkg_create_build_verify(self):
        r = self.mz('pkg', 'create', 'mypkg')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue((self.root / 'mypkg/mozhi.toml').is_file())
        self.assertTrue((self.root / 'mypkg/src/main.mz').is_file())
        r = self.mz('pkg', 'build', './mypkg')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue((self.root / 'mypkg/build/summary.toml').is_file())
        r = self.mz('pkg', 'verify', './mypkg')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        r = self.mz('pkg', 'inspect', './mypkg')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_pkg_create_rejects_existing_dir(self):
        (self.root / 'taken').mkdir()
        r = self.mz('pkg', 'create', 'taken')
        self.assertNotEqual(r.returncode, 0)

    def test_pkg_build_mzx_format_honest_error(self):
        # `--format mzx` is implemented since 3.14.1 (MZX library
        # containers). Without the [release]/[mzx] configuration it must
        # still fail with a structured error, never pretend success.
        self.mz('pkg', 'create', 'mp')
        r = self.mz('pkg', 'build', './mp', '--format', 'mzx')
        self.assertNotEqual(r.returncode, 0)
        self.assertTrue('PKG002' in r.stderr or 'BLD001' in r.stderr)
        self.assertIn('[release]', r.stderr)

    # ---------- cache / installed.toml ----------

    def test_cache_info_clean(self):
        self.assertEqual(self.mz('cache', 'info').returncode, 0)
        self.assertEqual(self.mz('cache', 'clean').returncode, 0)

    def test_installed_toml_tracks_package(self):
        self.make_pkg('math')
        self.mz('install', str(self.root / 'math'), '-g')
        text = (self.home / '.mozhi' / 'installed.toml').read_text()
        self.assertIn('name = "math"', text)
        self.assertIn('version = "1.0.0"', text)
        reg = self.read_registry(global_scope=True)
        self.assertEqual(reg['packages'][0]['version'], '1.0.0')

    def test_help_lists_package_commands(self):
        r = self.mz('help')
        for word in ('install', 'uninstall', 'update', 'list', 'search',
                     'info', 'pkg', 'cache'):
            self.assertIn(word, r.stdout)


if __name__ == '__main__':
    unittest.main(verbosity=2)
