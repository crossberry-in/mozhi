#!/usr/bin/env python3
"""Black-box tests of a real release binary; LEXER_RUNNER supports ARM64/QEMU."""
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

BIN = Path(os.environ['MOZHI_LEXER_BIN']).resolve()
RUNNER = shlex.split(os.environ.get('LEXER_RUNNER', ''))


class LexerBinaryTests(unittest.TestCase):
    def call(self, *args, source=b'', status=0, cwd=None):
        if isinstance(source, str):
            source = source.encode()
        result = subprocess.run([*RUNNER, str(BIN), *args], input=source,
                                capture_output=True, timeout=30, cwd=cwd)
        self.assertEqual(result.returncode, status, result.stderr.decode(errors='replace'))
        return result

    def test_version_and_help(self):
        self.assertIn(b'mozhi-lexer 0.1.0', self.call('--version').stdout)
        self.assertIn(b'--max-tokens', self.call('--help').stdout)

    def test_json_document_and_exact_spans(self):
        source = 'let தமிழ் = "hello\\n"\r\necho(42)'
        document = json.loads(self.call('--trivia', source=source).stdout)
        self.assertEqual(document['schema_version'], 1)
        self.assertTrue(document['summary']['success'])
        self.assertEqual(''.join(t['lexeme'] for t in document['tokens']), source)
        for token in document['tokens']:
            span = token['span']
            self.assertEqual(source.encode()[span['start']['offset']:span['end']['offset']].decode(), token['lexeme'])
        self.assertEqual(document['tokens'][-1]['kind'], 'EOF')

    def test_ndjson_records(self):
        records = [json.loads(line) for line in self.call('--format', 'ndjson', source='let x=2').stdout.splitlines()]
        self.assertEqual(records[0]['type'], 'header')
        self.assertEqual(records[-1]['type'], 'summary')
        self.assertEqual(records[-1]['summary']['token_count'], len(records) - 2)

    def test_table_escapes_source(self):
        table = self.call('--format', 'table', source='"hello\\nworld"').stdout
        self.assertTrue(table.startswith(b'LINE:COL\tBYTES\tKIND'))
        self.assertIn(b'STRING', table)

    def test_check_and_stats(self):
        result = self.call('--check', '--stats', source='fn ok() {}')
        self.assertEqual(result.stdout, b'')
        self.assertTrue(json.loads(result.stderr)['success'])
        result = self.call('--check', source='@', status=1)
        self.assertEqual(result.stdout, b'')
        self.assertIn(b'MZL001', result.stderr)

    def test_diagnostics_json_on_error(self):
        for source in ['@', '"unterminated', '/* unterminated', '0b102', '"\\u{D800}"', 'a\0b']:
            document = json.loads(self.call(source=source, status=1).stdout)
            self.assertFalse(document['summary']['success'])
            self.assertTrue(document['diagnostics'])

    def test_resource_limits(self):
        result = self.call('--max-tokens', '2', source='a b c', status=1)
        self.assertTrue(json.loads(result.stdout)['summary']['truncated'])
        result = self.call('--max-diagnostics', '1', source='@ @ @', status=1)
        self.assertEqual(len(json.loads(result.stdout)['diagnostics']), 1)
        self.call('--max-input-bytes', '3', source='abcd', status=2)
        self.call('--max-input-bytes', '4', source='abcd')
        self.call('--max-comment-depth', '1', source='/* /* */ */', status=1)

    def test_usage_and_input_errors(self):
        for args in [('--format', 'xml'), ('--max-tokens', '0'), ('--max-tokens',),
                     ('--no-such-option',), ('one', 'two')]:
            self.call(*args, status=2)
        self.call(source=b'\xff', status=2)
        self.call('--file', '/no/such/mozhi-lexer-input', status=2)

    def test_filenames_are_not_interpreted_as_flags(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / '--version'
            path.write_text('let name = 2')
            for args in [('--file', '--version'), ('--', '--version')]:
                doc = json.loads(self.call(*args, cwd=tmp).stdout)
                self.assertEqual(doc['tokens'][0]['kind'], 'CONST')
                self.assertEqual(doc['source'], '--version')

    def test_json_controls_and_large_integer_precision(self):
        document = json.loads(self.call(source='"\\0\\xFF\\u{1F600}" 900719925474099312345').stdout)
        self.assertEqual(document['tokens'][0]['value'], '\0ÿ😀')
        self.assertEqual(document['tokens'][1]['value'], '900719925474099312345')

    def test_many_tokens_and_multiline_positions(self):
        document = json.loads(self.call(source='let x=42\r\n' * 500).stdout)
        self.assertEqual(document['summary']['significant_count'], 2000)
        self.assertEqual(document['tokens'][-1]['span']['start']['line'], 501)


if __name__ == '__main__':
    unittest.main(verbosity=2)
