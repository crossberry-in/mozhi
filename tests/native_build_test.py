#!/usr/bin/env python3
"""Offline TOML/native build + package lifecycle tests (embedded compiler + cc)."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
BIN = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()
LAUNCHER = ROOT / 'npm/bin/mozhi.js'


class BuildFixture:
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mozhi-native-test-')
        self.root = Path(self.tmp.name)
        self.env = dict(os.environ, MOZHI_BIN=str(BIN),
                        MOZHI_NO_AI='1', HOME=str(self.root / 'home'))
        (self.root / 'main.mz').write_text('echo(42)\n')

    def tearDown(self):
        self.tmp.cleanup()

    def config(self, mode='native', output='dist/release/tool', extra='release = true\n'):
        (self.root / 'mozhi.toml').write_text(
            '[project]\nname = "tool"\nentry = "main.mz"\n[build]\n'
            'mode = "' + mode + '"\noutput = "' + output + '"\n' + extra)

    def run_cli(self, *args, ok=True, env=None):
        r = subprocess.run([str(BIN), '--no-ai', *args], cwd=self.root,
                           env=env or self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        return r


@unittest.skipUnless(BIN.is_file(), 'build C interpreter first')
class BuildConfigTests(BuildFixture, unittest.TestCase):
    def test_default_build_still_bundles_source(self):
        self.run_cli('build')
        self.assertIn('echo(42)', (self.root / 'dist/app.mz').read_text())

    def test_interpreter_mode_custom_output_and_project_run(self):
        self.config('interpreter', 'release/source.mz')
        self.run_cli('build')
        self.assertIn('echo(42)', (self.root / 'release/source.mz').read_text())
        self.assertEqual(self.run_cli('run').stdout.strip(), '42')

    def test_bad_modes_types_and_keys_fail(self):
        for fields in ['mode = "rust"', 'mode = true', 'release = "true"', 'output = false', 'typo = true']:
            with self.subTest(fields=fields):
                (self.root / 'mozhi.toml').write_text('[build]\n' + fields + '\n')
                self.assertIn('invalid build.', self.run_cli('build', ok=False).stderr)

    def test_output_rejects_escape_and_source_overwrite(self):
        for output in ['../escape', '/tmp/escape', 'main.mz']:
            with self.subTest(output=output):
                self.config('interpreter', output)
                self.run_cli('build', ok=False)
                self.assertEqual((self.root / 'main.mz').read_text(), 'echo(42)\n')

    def test_symlink_output_directory_rejected(self):
        (self.root / 'elsewhere').mkdir()
        (self.root / 'release').symlink_to(self.root / 'elsewhere')
        self.config('interpreter', 'release/tool')
        self.run_cli('build', ok=False)
        self.assertFalse((self.root / 'elsewhere/tool').exists())

    def test_missing_system_compiler_is_actionable(self):
        self.config()
        env = dict(self.env, CC=str(self.root / 'missing-cc'))
        self.assertIn('cannot start C compiler', self.run_cli('build', ok=False, env=env).stderr)

    def test_cli_rejects_unknown_options(self):
        for args in [('build', '--mode', 'rust'), ('build', '--mode'), ('build', '--typo')]:
            self.run_cli(*args, ok=False)


@unittest.skipUnless(BIN.is_file(), 'build unified Mozhi CLI for native tests')
class NativeBuildTests(BuildFixture, unittest.TestCase):
    def test_both_public_commands_use_embedded_compiler(self):
        self.config()
        # A separate backend must never be executed, even if PATH or the old
        # environment override supplies one. Keep the host cc/linker on PATH.
        tools = self.root / 'tools'
        tools.mkdir()
        trap = tools / 'mozhi-fast'
        trap.write_text('#!/bin/sh\necho forbidden-separate-compiler >&2\nexit 93\n')
        trap.chmod(0o755)
        env = dict(self.env, PATH=str(tools) + os.pathsep + os.environ['PATH'],
                   MOZHI_FAST_BIN=str(trap))
        for name in ('mozhi', 'mz'):
            alias = tools / name
            alias.symlink_to(BIN)
            result = subprocess.run([str(alias), 'build'], cwd=self.root, env=env,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotIn('forbidden-separate-compiler', result.stderr)
            binary = self.root / 'dist/release/tool'
            self.assertEqual(subprocess.check_output([str(binary)], text=True).strip(), '42')
            binary.unlink()

    def test_real_executable_without_source_or_interpreter(self):
        self.config()
        (self.root / 'main.mz').write_text(
            'fn twice(n) { return n * 2 }\nlet total = 0\nlet i = 0\n'
            'while i < 10 { total = total + twice(i) i = i + 1 }\necho(total)\n')
        self.run_cli('build')
        binary = self.root / 'dist/release/tool'
        self.assertEqual(binary.read_bytes()[:4], b'\x7fELF')
        (self.root / 'main.mz').unlink()
        r = subprocess.run([str(binary)], capture_output=True, text=True, env={'PATH': '/nonexistent'}, timeout=5)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), '90')

    def test_project_run_uses_native_mode(self):
        self.config()
        self.assertEqual(self.run_cli('run').stdout.strip(), '42')

    def test_debug_and_cli_overrides(self):
        self.config('interpreter', 'unused/source.mz')
        self.run_cli('build', '--mode', 'native', '--debug', '-o', 'custom/tool')
        self.assertEqual((self.root / 'custom/tool').read_bytes()[:4], b'\x7fELF')

    def test_unsupported_native_program_preserves_previous_binary(self):
        self.config()
        self.run_cli('build')
        binary = self.root / 'dist/release/tool'
        old = binary.read_bytes()
        for source in ['import math\necho(1)', 'enum Kind { A }', 'let a = [1, 2]', 'echo(unknown())']:
            (self.root / 'main.mz').write_text(source)
            self.run_cli('build', ok=False)
            self.assertEqual(binary.read_bytes(), old)

    def test_failed_c_compiler_preserves_binary_and_cleans_staging(self):
        self.config()
        self.run_cli('build')
        binary = self.root / 'dist/release/tool'
        old = binary.read_bytes()
        env = dict(self.env, CC=str(self.root / 'missing-cc'))
        self.run_cli('build', ok=False, env=env)
        self.assertEqual(binary.read_bytes(), old)
        self.assertEqual(list(binary.parent.glob('.mozhi-native-*')), [])

    def test_functions_recursion_scope_for_and_string_escaping(self):
        self.config()
        (self.root / 'main.mz').write_text(
            'fn fib(n) { if n < 2 { return n } return fib(n - 1) + fib(n - 2) }\n'
            'let total = 0\nfor i = 0; i < 5; i = i + 1 { total = total + i }\n'
            'echo(fib(10) + total)\necho("line\\nquote\\\"")\n')
        self.run_cli('build')
        r = subprocess.run([str(self.root / 'dist/release/tool')], capture_output=True, text=True, timeout=5)
        self.assertEqual(r.stdout, '65\nline\nquote"\n')

    def test_package_binary_round_trip_and_source_import(self):
        (self.root / 'src').mkdir()
        (self.root / 'src/mod.mz').write_text('fn value() { return 7 }\n')
        (self.root / 'mozhi.toml').write_text(
            '[package]\nname = "tool"\nversion = "1.0.0"\nentry = "src/mod.mz"\n'
            'binary = "dist/release/tool"\n[project]\nname = "tool"\nentry = "main.mz"\n'
            '[build]\nmode = "native"\noutput = "dist/release/tool"\nrelease = true\n')
        result = subprocess.run(['node', str(LAUNCHER), 'pkg', 'build', '.', '--native'],
                                cwd=self.root, env=self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        result = subprocess.run(['node', str(LAUNCHER), 'install', './tool.mz.pkg.zip', '--local'],
                                cwd=self.root, env=self.env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        binary = self.root / '.mozhi/pkg/tool/dist/release/tool'
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.stdout.strip(), '42')
        script = self.root / 'use.mz'; script.write_text('import tool\nassert_eq(tool.value(), 7)\n')
        self.run_cli('run', 'use.mz')


if __name__ == '__main__':
    unittest.main(verbosity=2)
