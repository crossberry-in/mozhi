#!/usr/bin/env python3
"""Differential VM/frame tests plus C scalar/overflow regressions."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
C = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()
VM = Path(os.environ.get('MOZHI_FAST_BIN', ROOT / 'mozhi-fast/target/release/mozhi-fast')).resolve()
BEFORE = os.environ.get('MOZHI_VM_BEFORE')


class RuntimeTests(unittest.TestCase):
    def execute(self, binary, source, files=None, bytecode=False):
        with tempfile.TemporaryDirectory(prefix='mozhi-perf-regression-') as tmp:
            work = Path(tmp)
            for name, text in (files or {}).items():
                (work / name).write_text(text)
            script = work / 'main.mz'
            script.write_text(source)
            env = dict(os.environ, MOZHI_NO_AI='1')
            if bytecode:
                subprocess.run([str(binary), 'build', 'main.mz'], cwd=work, env=env,
                               check=True, capture_output=True, timeout=10)
                command = [str(binary), 'run', 'main.mzb']
            else:
                command = ([str(binary), '--no-ai', 'main.mz'] if binary == C
                           else [str(binary), 'main.mz'])
            result = subprocess.run(command, cwd=work, env=env, capture_output=True, text=True, timeout=15)
            return result.returncode, result.stdout, result.stderr

    def check_vm(self, source, expected=None, files=None):
        current = self.execute(VM, source, files)
        self.assertEqual(current[0], 0, current[2])
        if expected is not None:
            self.assertEqual(current[1].strip(), expected)
        if BEFORE:
            baseline = self.execute(Path(BEFORE).resolve(), source, files)
            self.assertEqual(current, baseline)
        compiled = self.execute(VM, source, files, bytecode=True)
        self.assertEqual(current, compiled)

    @unittest.skipUnless(VM.is_file(), 'build Rust VM first')
    def test_loop_locals_and_branch_assignment(self):
        self.check_vm('let i=0 let sum=0 while i<50 { if i%2==0 { sum=sum+i } i=i+1 } echo(sum)', '600')

    @unittest.skipUnless(VM.is_file(), 'build Rust VM first')
    def test_closure_capture_is_original_snapshot_semantics(self):
        self.check_vm('let value=3 let i=0 while i<2 { value=value+1 i=i+1 } '
                      'fn read() { return value } value=99 echo(read())', '5')

    @unittest.skipUnless(VM.is_file(), 'build Rust VM first')
    def test_loop_function_exports_current_local_state(self):
        self.check_vm('fn make(n) { let i=0 while i<n { i=i+1 } fn read() { return i } return read } '
                      'let a=make(7) let b=make(9) echo(a()) echo(b())', '7\n9')

    @unittest.skipUnless(VM.is_file(), 'build Rust VM first')
    def test_parameter_shadowing_recursion_and_builtin_shadowing(self):
        self.check_vm('fn sum(n) { if n<=0 { return 0 } return n+sum(n-1) } '
                      'fn count(n) { let i=0 while i<n { i=i+1 } return i } '
                      'let len=4 let i=0 while i<3 { len=len+1 i=i+1 } '
                      'echo(sum(12)) echo(count(8)) echo(len)', '78\n8\n7')

    @unittest.skipUnless(VM.is_file(), 'build Rust VM first')
    def test_array_aliases_are_not_copied(self):
        self.check_vm('let a=[0] let b=a let i=0 while i<10 { a[0]=a[0]+1 i=i+1 } echo(b[0])', '10')

    @unittest.skipUnless(VM.is_file(), 'build Rust VM first')
    def test_module_exports_and_import_overwrites_cached_alias(self):
        self.check_vm('let lib=9 let i=0 while i<1 { i=i+1 } '
                      'import lib from "./lib.mz" echo(lib.value()) echo(lib.fact(5))',
                      'null\n120', {'lib.mz': 'let x=0 while x<11 { x=x+1 } '
                                            'fn value() { return x } '
                                            'fn fact(n) { if n<=1 { return 1 } return n*fact(n-1) }'})

    @unittest.skipUnless(VM.is_file(), 'build Rust VM first')
    def test_errors_and_partial_module_exports_still_match_baseline(self):
        files = {'lib.mz': 'let x=0 while x<5 { x=x+1 } let a=[1] echo(a[99])'}
        # The existing compiler/VM exports null here. Differential equality
        # guards compatibility; this test does not claim to fix module exports.
        self.check_vm('import lib from "./lib.mz" echo(lib.x)', 'null', files)

    @unittest.skipUnless(C.is_file(), 'build C interpreter first')
    def test_i64_precision_and_overflow_promotion(self):
        source = '''assert_eq(9007199254740993 + 2, 9007199254740995)
assert_eq(3037000499 * 3037000499, 9223372030926249001)
assert_eq(9223372036854775807 + 0, 9223372036854775807)
assert_eq(typeof(9223372036854775807 + 1), "float")
assert_eq(typeof(3037000500 * 3037000500), "float")
let minimum = -9223372036854775807 - 1
assert_eq(typeof(minimum / -1), "float")
assert_eq(minimum % -1, 0)
assert_eq(-7 % 3, -1)
assert_eq(-7 / 3, -2)
let a=42 let b=a a=a+1 assert_eq(b,42)
let i=0 while i<10000 { let x=i*3 let y=1.25 x=x+1 assert_eq(y,1.25) i=i+1 }
echo("ok")
'''
        result = self.execute(C, source)
        self.assertEqual(result[:2], (0, 'ok\n'), result[2])

    @unittest.skipUnless(C.is_file(), 'build C interpreter first')
    def test_numeric_errors_keep_diagnostic_codes(self):
        for expression in ('1 / 0', '1 % 0'):
            result = self.execute(C, 'echo(' + expression + ')')
            self.assertNotEqual(result[0], 0)
            self.assertIn('RUNTIME002', result[2])


if __name__ == '__main__':
    unittest.main(verbosity=2)
