#!/usr/bin/env python3
"""Test the Phase-1 benchmark oracle/guards, not synthetic performance results."""
import importlib.util
from pathlib import Path
import platform
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('armbench', ROOT / 'benchmarks/native311_arm64.py')
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)


class BenchmarkTests(unittest.TestCase):
    def test_affine_oracle_matches_iterative_integer_reference(self):
        for n in [1, 2, 3, 31, 128, 1000, 20000]:
            x = 123456789
            for _ in range(n):
                x = (1664525*x + 1013904223) % (1 << 32)
            self.assertEqual(bench.lcg(n), x)
        self.assertEqual(bench.lcg(10_000_000), 2950074261)

    def test_loop_oracles_include_negative_and_odd_inputs(self):
        for n in [1, 2, 31, 10000000]:
            self.assertEqual(bench.expected('add', n), f'{7+3*n}\n')
            self.assertEqual(bench.expected('sub', n), f'{7-3*n}\n')
            self.assertEqual(bench.expected('mul', n), f'{7 if n%2 == 0 else -7}\n')
            self.assertEqual(bench.expected('compare', n), f'{n}\n')

    @unittest.skipIf(platform.machine() == 'aarch64', 'non-ARM refusal guard')
    def test_non_arm_host_cannot_silently_report_arm_performance(self):
        r = subprocess.run([sys.executable, '-B', str(ROOT / 'benchmarks/native311_arm64.py'),
            '--before', '/absent-before', '--after', '/absent-after', '--output', '/unused'],
            capture_output=True, timeout=5)
        self.assertEqual(r.returncode, 2)
        self.assertIn(b'requires actual Linux ARM64', r.stderr)


if __name__ == '__main__':
    unittest.main(verbosity=2)
