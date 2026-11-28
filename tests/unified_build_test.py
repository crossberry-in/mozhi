#!/usr/bin/env python3
"""The public Mozhi CLI builds native code without a separate Mozhi backend."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
BIN = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()


@unittest.skipUnless(BIN.is_file(), 'build Mozhi first')
class UnifiedBuildTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mozhi-unified-build-')
        self.root = Path(self.tmp.name)
        self.source = self.root / 'main.mz'
        self.source.write_text('echo(42)\n')
        self.env = dict(os.environ, MOZHI_NO_AI='1')
        # Both old discovery mechanisms must be ignored, not silently used.
        tools = self.root / 'tools'
        tools.mkdir()
        forbidden = tools / 'mozhi-fast'
        forbidden.write_text('#!/bin/sh\necho forbidden-backend >&2\nexit 93\n')
        forbidden.chmod(0o755)
        self.env.update(MOZHI_FAST_BIN=str(forbidden),
                        PATH=str(tools) + os.pathsep + os.environ['PATH'])
        for name in ('mozhi', 'mz'):
            (tools / name).symlink_to(BIN)

    def tearDown(self):
        self.tmp.cleanup()

    def cli(self, *args, alias='mozhi', ok=True, env=None):
        result = subprocess.run([str(self.root / 'tools' / alias), *args],
                                cwd=self.root, env=env or self.env,
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode == 0, ok, result.stdout + result.stderr)
        self.assertNotIn('forbidden-backend', result.stderr)
        return result

    def executable(self, output='dist/tool'):
        result = subprocess.run([str(self.root / output)], capture_output=True,
                                text=True, env={'PATH': '/nonexistent'}, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def test_both_aliases_build_without_external_mozhi_command(self):
        for alias in ('mozhi', 'mz'):
            self.cli('build', '--mode', 'native', '-o', 'dist/tool', alias=alias)
            self.assertEqual(self.executable(), '42\n')

    def test_single_toml_mode_and_project_run(self):
        (self.root / 'mozhi.toml').write_text(
            '[project]\nname = "tool"\nentry = "main.mz"\n'
            '[build]\nmode = "native"\noutput = "release/tool"\nrelease = true\n')
        self.assertEqual(self.cli('run').stdout, '42\n')
        self.assertEqual(self.executable('release/tool'), '42\n')

    def test_executable_does_not_need_its_source(self):
        self.source.write_text('fn twice(n) { return n * 2 }\necho(twice(21))\n')
        self.cli('build', '--mode', 'native', '--debug', '-o', 'dist/tool')
        self.source.unlink()
        self.assertEqual(self.executable(), '42\n')

    def test_failed_build_preserves_previous_executable(self):
        self.cli('build', '--mode', 'native', '-o', 'dist/tool')
        old = (self.root / 'dist/tool').read_bytes()
        for unsupported in ('import math', 'let a = [1, 2]', 'echo(9007199254740993)'):
            self.source.write_text(unsupported + '\n')
            self.cli('build', '--mode', 'native', '-o', 'dist/tool', ok=False)
            self.assertEqual((self.root / 'dist/tool').read_bytes(), old)
        self.source.write_text('echo(42)\n')
        result = self.cli('build', '--mode', 'native', '-o', 'dist/tool', ok=False,
                          env=dict(self.env, CC=str(self.root / 'missing-cc')))
        self.assertIn('cannot start C compiler', result.stderr)
        self.assertEqual((self.root / 'dist/tool').read_bytes(), old)
        self.assertEqual(list((self.root / 'dist').glob('.mozhi-native-*')), [])

    def test_output_paths_and_modes_are_validated(self):
        for output in ('../escape', '/tmp/mozhi-escape', 'main.mz'):
            self.cli('build', '--mode', 'native', '-o', output, ok=False)
        self.cli('build', '--mode', 'rust', ok=False)
        self.assertEqual(self.source.read_text(), 'echo(42)\n')

    def test_interpreter_bundle_remains_the_default(self):
        self.cli('build')
        self.assertIn('echo(42)', (self.root / 'dist/app.mz').read_text())
        self.assertEqual(self.cli('main.mz').stdout, '42\n')


if __name__ == '__main__':
    unittest.main(verbosity=2)
