#!/usr/bin/env python3
"""Native CLI stdin conformance. Python/bash are test drivers, never runtime fallbacks.
Build first: cargo build --offline --locked --release -p mozhi -p mozhi-engine
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ.get('MOZHI_311_BIN', ROOT / 'target/release/mz')).resolve()
SOURCE_LIMIT = 1 << 20


class StdinTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='mozhi stdin தமிழ் ')
        self.addCleanup(self.temp.cleanup)
        self.cwd = Path(self.temp.name)

    def invoke(self, *args, source=b'', code=0, **options):
        result = subprocess.run([str(BIN), *map(str, args)], input=source,
                                cwd=self.cwd, env={'PATH': ''},
                                capture_output=True, timeout=10, **options)
        self.assertEqual(result.returncode, code, result.stderr)
        return result

    def test_dash_source_and_no_runtime_tools(self):
        result = self.invoke('-', source=b'echo("Hello from Mozhi") let x=100 echo(x*2)')
        self.assertEqual(result.stdout, b'Hello from Mozhi\n200\n')
        self.assertEqual(result.stderr, b'')

    def test_explicit_run_dash_and_optimization(self):
        for opt in ['-O0', '-O1']:
            with self.subTest(opt=opt):
                self.assertEqual(self.invoke('run', '-', opt, source=b'echo(6*7)').stdout, b'42\n')
                self.assertEqual(self.invoke('-', opt, source=b'echo(6*7)').stdout, b'42\n')

    def test_unicode_and_crlf_source(self):
        source = 'echo("வணக்கம் 🌍")\r\nlet x=7\r\necho(x)\r\n'.encode()
        self.assertEqual(self.invoke('-', source=source).stdout, 'வணக்கம் 🌍\n7\n'.encode())

    def test_empty_and_comments_only(self):
        for source in [b'', b' \n\t', '# தமிழ்\n// comment\n'.encode()]:
            with self.subTest(source=source):
                self.assertEqual(self.invoke('-', source=source).stdout, b'')

    def test_reads_until_eof_not_first_line(self):
        self.assertEqual(self.invoke('-', source=b'echo(1)\necho(2)\necho(3)').stdout,
                         b'1\n2\n3\n')

    def test_exact_source_limit(self):
        source = b'echo(42)\n' + b' ' * (SOURCE_LIMIT - len(b'echo(42)\n'))
        self.assertEqual(self.invoke('-', source=source).stdout, b'42\n')

    def test_excess_source_rejected_before_execution(self):
        result = self.invoke('-', source=b'echo(42)\n' + b' ' * SOURCE_LIMIT, code=1)
        self.assertEqual(result.stdout, b'')
        self.assertIn(b'<stdin>', result.stderr)
        self.assertIn(b'1048576 bytes', result.stderr)

    def test_existing_frontend_budgets_still_apply(self):
        result = self.invoke('-', source=b'echo(1)\n' * 2200, code=1)
        self.assertEqual(result.stdout, b'')
        self.assertIn(b'budget', result.stderr)

    def test_no_project_or_literal_dash_file_lookup(self):
        (self.cwd/'mozhi.toml').write_text('INVALID PROJECT DO NOT READ')
        (self.cwd/'-').write_text('echo("WRONG SOURCE")')
        before = {p.name: p.read_bytes() for p in self.cwd.iterdir()}
        self.assertEqual(self.invoke('-', source=b'echo(42)').stdout, b'42\n')
        after = {p.name: p.read_bytes() for p in self.cwd.iterdir()}
        self.assertEqual(before, after, 'stdin execution wrote files into cwd')

    def test_check_and_build_stdin_round_trip(self):
        source = b'fn add(a,b){return a+b} echo(add(20,22))'
        self.assertIn(b'checked', self.invoke('check', '-', source=source).stdout)
        self.invoke('build', '-', '-o', 'program.mzx', source=source)
        self.assertEqual((self.cwd/'program.mzx').read_bytes()[:4], b'MZX\0')
        self.assertFalse((self.cwd/'program.mzx').stat().st_mode & 0o111)
        self.invoke('verify', 'program.mzx')
        self.assertEqual(self.invoke('run', 'program.mzx').stdout, b'42\n')

    def test_build_stdin_standalone_without_source_file(self):
        self.invoke('build', '-', '--standalone', '-o', 'hello', source=b'echo(42)')
        self.assertEqual(sorted(p.name for p in self.cwd.iterdir()), ['hello'])
        result = subprocess.run([str(self.cwd/'hello')], cwd=self.cwd,
                                env={'PATH': ''}, capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, b'42\n')

    def test_stdin_build_matches_file_artifact_and_golden(self):
        fixture = ROOT/'tests/fixtures/native311/scalar.mz'
        self.invoke('build', '-', '-o', 'stdin.mzx', source=fixture.read_bytes())
        self.invoke('build', fixture, '-o', 'file.mzx')
        self.assertEqual((self.cwd/'stdin.mzx').read_bytes(), (self.cwd/'file.mzx').read_bytes())
        self.assertEqual((self.cwd/'stdin.mzx').read_bytes(), fixture.with_suffix('.mzx').read_bytes())

    def test_bad_options_fail_before_waiting_for_stdin(self):
        cases = [(['build', '-'], b'explicit -o'),
                 (['build', '-', '-o', '-'], b'not a build output'),
                 (['verify', '-'], b'source-only'),
                 (['inspect', '-'], b'source-only'),
                 (['-', '--unknown'], b'unsupported'),
                 (['-', '--fuel', 'invalid'], b'invalid fuel')]
        for args, diagnostic in cases:
            with self.subTest(args=args):
                child = subprocess.Popen([str(BIN), *args], cwd=self.cwd,
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         stderr=subprocess.PIPE, env={'PATH': ''})
                try:
                    self.assertEqual(child.wait(timeout=5), 1)
                    stdout, stderr = child.communicate()
                    self.assertEqual(stdout, b'')
                    self.assertIn(diagnostic, stderr)
                finally:
                    if child.poll() is None:
                        child.kill()
                    child.communicate()

    def test_syntax_error_has_stdin_line_column(self):
        result = self.invoke('-', source='echo("தமிழ்")\n  @'.encode(), code=1)
        self.assertEqual(result.stdout, b'')
        self.assertIn(b'<stdin>:2:3:', result.stderr)
        self.assertIn(b'SRC001 at byte ', result.stderr)

    def test_invalid_utf8_and_nul(self):
        for source in [b'echo(42)\n\xff', b'echo(42)\n\0']:
            with self.subTest(source=source):
                result = self.invoke('-', source=source, code=1)
                self.assertEqual(result.stdout, b'')
                self.assertIn(b'<stdin>', result.stderr)
                self.assertIn(b'SRC001', result.stderr)

    def test_json_diagnostics(self):
        result = self.invoke('--json', '-', source=b'let x =', code=1)
        error = json.loads(result.stderr)
        self.assertTrue(error['experimental'])
        self.assertIn('<stdin>', error['error'])
        self.assertEqual(result.stdout, b'')

    def test_runtime_error_fuel_output_and_stats(self):
        for args, source, expected in [
                ([], b'echo(1/0)', b'zero'),
                (['--fuel', '1'], b'while true {}', b'fuel'),
                (['--deny-output'], b'echo(1)', b'stdout')]:
            with self.subTest(args=args):
                result = self.invoke('-', *args, source=source, code=1)
                self.assertIn(expected, result.stderr.lower())
                self.assertIn(b'<stdin>', result.stderr)
        result = self.invoke('-', '--stats', source=b'echo(1)')
        self.assertEqual(result.stdout, b'1\n')
        self.assertIn(b'blocks=', result.stderr)
        # Existing engine quota must also apply to stdin-sourced programs.
        result = self.invoke('-', source=b'for i=0; i<600000; i+=1 {echo(1)}', code=1)
        self.assertIn(b'output', result.stderr.lower())
        self.assertEqual(result.stdout, b'')

    def test_stdin_never_auto_decodes_mzx(self):
        golden = ROOT/'tests/fixtures/native311/scalar.mzx'
        result = self.invoke('-', source=golden.read_bytes(), code=1)
        self.assertIn(b'<stdin>', result.stderr)
        self.assertNotIn(b'unknown command', result.stderr)

    @unittest.skipUnless(os.name == 'posix', 'POSIX file descriptors required')
    def test_input_read_error(self):
        fd = os.open(self.cwd, os.O_RDONLY)
        try:
            result = subprocess.run([str(BIN), '-'], stdin=fd, cwd=self.cwd,
                                    capture_output=True, timeout=5)
        finally:
            os.close(fd)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, b'')
        self.assertIn(b'<stdin>: failed to read source', result.stderr)

    @unittest.skipUnless(shutil.which('bash') and shutil.which('cat'), 'shell test drivers required')
    def test_heredoc_custom_delimiter_pipeline_and_redirection(self):
        source = 'echo("Hello from Mozhi")\nlet x = 100\necho(x * 2)\n'
        program = self.cwd/'program.mz'
        program.write_text(source)
        env = {**os.environ, 'MZ': str(BIN), 'PROGRAM': str(program)}
        commands = [
            '"$MZ" - <<\'MZ\'\n'+source+'MZ\n',
            '"$MZ" - <<\'MOZHI\'\n'+source+'MOZHI\n',
            'set -o pipefail; cat "$PROGRAM" | "$MZ" -',
            '"$MZ" - < "$PROGRAM"']
        for command in commands:
            with self.subTest(command=command):
                result = subprocess.run(['bash', '-c', command], cwd=self.cwd, env=env,
                                        capture_output=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, b'Hello from Mozhi\n200\n')

    def test_unimplemented_host_libraries_fail_without_side_effects(self):
        marker = self.cwd/'SHOULD_NOT_EXIST'
        source = b'import shell\nshell.run("touch SHOULD_NOT_EXIST")'
        result = self.invoke('-', source=source, code=1)
        self.assertIn(b'SRC001', result.stderr)
        self.invoke('--allow-shell', '-', source=source, code=1)
        self.assertFalse(marker.exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
