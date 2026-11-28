#!/usr/bin/env python3
"""Validate bundled offline help and every runnable Markdown example, O0/O1/MZX.
No network, publishing, browser or repository-relative runtime lookup is needed.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ.get('MOZHI_311_BIN', ROOT / 'target/release/mz')).resolve()
DOCS = ROOT / 'docs/native311'

class DocsTests(unittest.TestCase):
    def invoke(self, *args, cwd, ok=True):
        r = subprocess.run([str(BIN), *map(str, args)], cwd=cwd, env={'PATH': ''},
                           capture_output=True, timeout=10)
        self.assertEqual(r.returncode, 0 if ok else 1, r.stderr)
        return r

    def test_every_local_topic_is_bundled_and_available_outside_checkout(self):
        with tempfile.TemporaryDirectory() as temp:
            for doc in sorted(DOCS.glob('*.md')):
                r = self.invoke('help', doc.stem, cwd=temp)
                self.assertEqual(r.stdout, doc.read_bytes(), doc.name)
            self.assertEqual(self.invoke('help', cwd=temp).stdout, (DOCS/'index.md').read_bytes())
            for alias, topic in [('arrays','collections'),('exceptions','errors'),('unicode','strings'),('for','control-flow')]:
                self.assertEqual(self.invoke('help', alias, cwd=temp).stdout, (DOCS/f'{topic}.md').read_bytes())
            for invalid in ['../../README', 'missing', '/etc/passwd']:
                r = self.invoke('help', invalid, cwd=temp, ok=False)
                self.assertIn(b'Available:', r.stderr)
                self.assertIn(b'CLI004', r.stderr)

    def test_all_documented_examples_execute_as_source_and_mzx(self):
        count = 0
        pattern = r'```mozhi\n(.*?)\n```\s*Expected output:\s*```text\n(.*?)```'
        with tempfile.TemporaryDirectory() as temp:
            p = Path(temp)
            for doc in sorted(DOCS.glob('*.md')):
                text = doc.read_text()
                examples = re.findall(pattern, text, re.S)
                self.assertEqual(text.count('```mozhi'), len(examples), doc.name)
                for n, (source, expected) in enumerate(examples):
                    count += 1
                    src = p / f'{doc.stem}-{n}.mz'
                    src.write_text(source)
                    for opt in ['-O0','-O1']:
                        with self.subTest(doc=doc.name, opt=opt):
                            self.assertEqual(self.invoke('run',src,opt,cwd=temp).stdout,expected.encode())
                            out = src.with_suffix('.mzx')
                            self.invoke('build',src,'-o',out,opt,cwd=temp)
                            self.assertEqual(self.invoke('run',out,cwd=temp).stdout,expected.encode())
            self.assertGreaterEqual(count, 10)

if __name__ == '__main__':
    unittest.main(verbosity=2)
