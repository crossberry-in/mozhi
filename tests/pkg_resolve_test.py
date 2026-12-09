#!/usr/bin/env python3
"""Offline package resolver tests. Requires only Python and a C++17 compiler, not SQLite."""
import ctypes
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
BIN = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()


class Info(ctypes.Structure):
    _fields_ = [(key, ctypes.c_char_p) for key in ('name', 'version', 'root', 'entry')]


class PackageResolverTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix='mozhi-resolver-build-')
        lib = Path(cls.build.name) / 'resolver.so'
        subprocess.run(shlex.split(os.environ.get('CXX', 'c++')) + [
            '-std=c++17', '-Wall', '-Wextra', '-Werror', '-fPIC', '-shared',
            '-I' + str(ROOT / 'interpreter/include'),
            str(ROOT / 'interpreter/src/mz_pkg.cpp'), '-o', str(lib)], check=True)
        cls.lib = ctypes.CDLL(str(lib))
        cls.lib.mz_pkg_resolve.argtypes = [ctypes.c_char_p, ctypes.POINTER(Info)]
        cls.lib.mz_pkg_resolve.restype = ctypes.c_int
        cls.lib.mz_pkg_info_free.argtypes = [ctypes.POINTER(Info)]
        cls.lib.mz_pkg_set_current_dir.argtypes = [ctypes.c_char_p]

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.old_cwd = Path.cwd()
        self.old_env = dict(os.environ)
        self.tmp = tempfile.TemporaryDirectory(prefix='mozhi-resolver-')
        self.root = Path(self.tmp.name)
        os.chdir(self.root)
        os.environ['HOME'] = str(self.root / 'home')
        os.environ.pop('MZ_LIB', None)
        self.lib.mz_pkg_set_current_dir(None)

    def tearDown(self):
        self.lib.mz_pkg_set_current_dir(None)
        os.chdir(self.old_cwd)
        os.environ.clear()
        os.environ.update(self.old_env)
        self.tmp.cleanup()

    def package(self, folder='nx_modules/tool', entry='src/mod.mz', manifest='package.toml', explicit=False):
        folder = self.root / folder
        folder.mkdir(parents=True, exist_ok=True)
        text = '[package]\nname = "tool"\nversion = "1.0.0"\n'
        if explicit:
            text += '[module]\nentry = "' + entry + '"\n'
        (folder / manifest).write_text(text)
        file = folder / entry
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text('fn hello() { return "ok" }\n')
        return folder

    def resolve(self, name='tool'):
        info = Info()
        found = self.lib.mz_pkg_resolve(name.encode(), ctypes.byref(info))
        try:
            if not found:
                self.assertIsNone(info.root)
                return None
            return (Path(info.root.decode()).resolve(), info.entry.decode(),
                    info.name.decode() if info.name else None)
        finally:
            self.lib.mz_pkg_info_free(ctypes.byref(info))

    def test_default_nxc_layout(self):
        pkg = self.package()
        self.assertEqual(self.resolve(), (pkg, 'src/mod.mz', 'tool'))

    def test_mozhi_manifest(self):
        pkg = self.package(manifest='mozhi.toml')
        self.assertEqual(self.resolve()[0], pkg)

    def test_script_context_from_unrelated_working_directory(self):
        pkg = self.package('project/nx_modules/tool')
        script = self.root / 'project/src'; script.mkdir()
        self.lib.mz_pkg_set_current_dir(str(script).encode())
        self.assertEqual(self.resolve()[0], pkg)

    def test_sibling_dependency_from_package_context(self):
        pkg = self.package('project/nx_modules/tool')
        other = self.root / 'project/nx_modules/consumer'; other.mkdir()
        self.lib.mz_pkg_set_current_dir(str(other).encode())
        self.assertEqual(self.resolve()[0], pkg)

    def test_nearest_nx_modules_wins(self):
        self.package()
        pkg = self.package('src/nx_modules/tool')
        self.lib.mz_pkg_set_current_dir(str(self.root / 'src').encode())
        self.assertEqual(self.resolve()[0], pkg)

    def test_local_mozhi_packages_retain_priority(self):
        self.package()
        pkg = self.package('.mozhi/pkg/tool')
        self.assertEqual(self.resolve()[0], pkg)

    def test_nx_modules_precedes_global_install(self):
        self.package('home/.mozhi/pkg/tool')
        pkg = self.package()
        self.assertEqual(self.resolve()[0], pkg)

    def test_existing_mz_lib_pkg(self):
        pkg = self.package('custom/pkg/tool')
        os.environ['MZ_LIB'] = str(self.root / 'custom')
        self.assertEqual(self.resolve()[0], pkg)

    def test_nxc_custom_destination_via_mz_lib(self):
        pkg = self.package('vendor/tool')
        os.environ['MZ_LIB'] = str(self.root / 'vendor')
        self.assertEqual(self.resolve()[0], pkg)

    def test_global_install_still_resolves(self):
        pkg = self.package('home/.mozhi/pkg/tool')
        self.assertEqual(self.resolve()[0], pkg)

    def test_exact_name_before_hyphen_alias(self):
        pkg = self.package('nx_modules/my-tool')
        self.package('nx_modules/my_tool')
        self.assertEqual(self.resolve('my-tool')[0], pkg)

    def test_hyphen_alias(self):
        pkg = self.package('nx_modules/my_tool')
        self.assertEqual(self.resolve('my-tool')[0], pkg)

    def test_explicit_entry_is_honored(self):
        pkg = self.package(entry='lib/start.mz', explicit=True)
        self.assertEqual(self.resolve(), (pkg, 'lib/start.mz', 'tool'))

    def test_default_entry_fallbacks(self):
        for entry in ['src/tool.mz', 'tool.mz', 'mod.mz', 'main.mz', 'index.mz']:
            with self.subTest(entry=entry):
                pkg = self.package(entry=entry)
                self.assertEqual(self.resolve()[1], entry)
                (pkg / entry).unlink()

    def test_manifest_is_required(self):
        pkg = self.package()
        (pkg / 'package.toml').unlink()
        self.assertIsNone(self.resolve())

    def test_missing_entry_is_rejected(self):
        pkg = self.package()
        (pkg / 'src/mod.mz').unlink()
        self.assertIsNone(self.resolve())

    def test_unsafe_package_names_are_rejected(self):
        self.package()
        for name in ['../tool', '/tool', 'a/b', 'a\\b', 'http:tool', '..', 'tool\n']:
            with self.subTest(name=name):
                self.assertIsNone(self.resolve(name))

    def test_escaping_entry_is_rejected(self):
        pkg = self.package()
        (self.root / 'outside.mz').write_text('echo("outside")')
        (pkg / 'src/mod.mz').unlink()
        for entry in ['../../outside.mz', str(self.root / 'outside.mz')]:
            (pkg / 'package.toml').write_text('name = "tool"\nentry = "' + entry + '"\n')
            self.assertIsNone(self.resolve())

    def test_symlink_entry_cannot_escape_package(self):
        pkg = self.package()
        outside = self.root / 'outside.mz'; outside.write_text('echo("outside")')
        (pkg / 'src/mod.mz').unlink()
        (pkg / 'src/mod.mz').symlink_to(outside)
        self.assertIsNone(self.resolve())

    def test_symlink_manifest_cannot_escape_package(self):
        pkg = self.package()
        outside = self.root / 'outside.toml'
        (pkg / 'package.toml').rename(outside)
        (pkg / 'package.toml').symlink_to(outside)
        self.assertIsNone(self.resolve())

    def test_internal_symlink_entry_is_allowed(self):
        pkg = self.package(entry='actual.mz')
        (pkg / 'src').mkdir()
        (pkg / 'src/mod.mz').symlink_to('../actual.mz')
        self.assertEqual(self.resolve()[1], 'src/mod.mz')

    @unittest.skipUnless(BIN.is_file(), 'build interpreter for end-to-end imports')
    def test_interpreter_imports_nxc_package_and_sibling_dependency(self):
        pkg = self.package('project/nx_modules/tool')
        dep = self.package('project/nx_modules/dep')
        (dep / 'src/mod.mz').write_text('fn value() { return "dependency" }\n')
        (pkg / 'src/helper.mz').write_text('fn value() { return "helper" }\n')
        (pkg / 'src/mod.mz').write_text(
            'import helper from "src/helper.mz"\nimport dep\n'
            'fn hello() { return helper.value() + ":" + dep.value() }\n')
        # A same-named cwd file must not shadow a package-local helper.
        shadow = self.root / 'src/helper.mz'
        shadow.parent.mkdir()
        shadow.write_text('fn value() { return "wrong helper" }\n')
        script = self.root / 'project/src/main.mz'
        script.parent.mkdir()
        for statement in ['import tool', 'import tool from "tool"']:
            script.write_text(statement + '\nassert_eq(tool.hello(), "helper:dependency")\n')
            result = subprocess.run([str(BIN), '--no-ai', str(script)],
                                    text=True, capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(BIN.is_file(), 'build interpreter for end-to-end imports')
    def test_installed_package_shadows_native_module(self):
        """Spec 3.14.0 resolution order: installed packages take priority
        over the standard library, so a package named `math` shadows the
        builtin `math` module. Removing the package restores the builtin."""
        pkg = self.package('nx_modules/math')
        (pkg / 'src/mod.mz').write_text('pub fn sqrt(n) { return -1 }\n')
        script = self.root / 'native.mz'
        script.write_text('import math\nassert_eq(math.sqrt(16), -1)\n')
        result = subprocess.run([str(BIN), '--no-ai', str(script)],
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        # without the package the native stdlib answers again
        shutil.rmtree(self.root / 'nx_modules')
        script.write_text('import math\nassert_eq(math.sqrt(16), 4)\n')
        result = subprocess.run([str(BIN), '--no-ai', str(script)],
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main(verbosity=2)
