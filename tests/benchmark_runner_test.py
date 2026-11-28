#!/usr/bin/env python3
"""Unit tests of verification/reporting only; synthetic commands are never benchmarks."""
import argparse
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('compare', ROOT / 'benchmarks/compare.py')
compare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compare)


class RunnerTests(unittest.TestCase):
    def command(self, text):
        return [sys.executable, '-c', text]

    def measure(self, commands):
        args = argparse.Namespace(timeout=2, warmups=1, repetitions=3)
        with tempfile.TemporaryDirectory() as tmp:
            return compare.measure_case(commands, tmp, args, seed=1)

    def test_every_sample_is_verified_and_medians_are_real(self):
        command = self.command('print(42)')
        case = self.measure({'rust': command, 'python': command, 'c-after': command})
        self.assertTrue(case['three_language_reference_verified'])
        state = case['engines']['c-after']
        self.assertEqual(len(state['samples_s']), 3)
        self.assertEqual(state['median_s'], sorted(state['samples_s'])[1])

    def test_nonzero_exit_is_not_timed_as_success(self):
        command = self.command('print(42)')
        case = self.measure({'rust': command, 'python': command,
                             'c-after': self.command('raise SystemExit(1)')})
        self.assertEqual(case['engines']['c-after']['status'], 'error')
        self.assertNotIn('median_s', case['engines']['c-after'])

    def test_mismatched_output_never_gets_ratio(self):
        command = self.command('print(42)')
        case = self.measure({'rust': command, 'python': command,
                             'c-after': self.command('print(41)')})
        self.assertEqual(case['engines']['c-after']['status'], 'mismatch')
        self.assertNotIn('time_over_rust', case['engines']['c-after'])

    def test_reference_disagreement_is_fatal(self):
        with self.assertRaises(RuntimeError):
            self.measure({'rust': self.command('print(42)'), 'python': self.command('print(41)')})

    def test_timeout_is_explicit(self):
        with tempfile.TemporaryDirectory() as tmp:
            result = compare.invoke(self.command('import time; time.sleep(2)'), tmp, 0.01)
        self.assertEqual(result['status'], 'timeout')
        self.assertNotIn('seconds', result)


if __name__ == '__main__':
    unittest.main(verbosity=2)
