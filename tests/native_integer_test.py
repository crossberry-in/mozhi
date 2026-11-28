#!/usr/bin/env python3
"""Differential proof-directed native codegen tests; no external services.

MOZHI_NATIVE_EMITTER is a contributor driver: emitter INPUT.mz OUTPUT.c.
MOZHI_NATIVE_BASELINE_EMITTER optionally enables unchanged-fallback checks.
"""
import os
from pathlib import Path
import random
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
EMITTER = os.environ.get('MOZHI_NATIVE_EMITTER')
BASELINE = os.environ.get('MOZHI_NATIVE_BASELINE_EMITTER')
CLI = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()


@unittest.skipUnless(EMITTER and CLI.is_file(), 'provide emitter driver and build Mozhi')
class IntegerNativeTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='mozhi-native-integer-')
        self.root = Path(self.temp.name)
        self.source = self.root / 'main.mz'
        self.c = self.root / 'program.c'
        self.binary = self.root / 'program'

    def tearDown(self):
        self.temp.cleanup()

    def command(self, args, ok=True, env=None):
        r = subprocess.run(list(map(str, args)), cwd=self.root, env=env,
                           capture_output=True, text=True, timeout=40)
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        return r

    def generate(self, source):
        self.source.write_text(source + '\n')
        self.command([EMITTER, self.source, self.c])
        return self.c.read_text()

    def compare(self, source, expected=None, specialized=True):
        c = self.generate(source)
        if specialized:
            self.assertIn('proved int64-domain', c)
            self.assertNotIn('double', c)
            self.assertNotIn('fmod', c)
        interpreted = self.command([CLI, '--no-ai', self.source]).stdout
        if expected is not None:
            self.assertEqual(interpreted, expected)
        compilers = [os.environ.get('CC', 'gcc')]
        clang = shutil.which('clang')
        if clang and clang not in compilers:
            compilers.append(clang)
        for cc in compilers:
            for flags in (['-O0'], ['-O3'], ['-O1', '-fsanitize=undefined', '-fno-sanitize-recover=undefined']):
                self.command([cc, '-std=c11', *flags, self.c, '-lm', '-o', self.binary])
                self.assertEqual(self.command([self.binary]).stdout, interpreted, (source, cc, flags))
        return c

    def test_exact_large_integers_and_signed_limits(self):
        self.compare('echo(9007199254740993) echo(9223372036854775807) echo(-9223372036854775807-1)',
                     '9007199254740993\n9223372036854775807\n-9223372036854775808\n')
        self.compare('echo(4294967295+1) echo(9007199254740993-9007199254740992)', '4294967296\n1\n')

    def test_negative_division_and_remainder(self):
        self.compare('echo(-7/3) echo(-7%3) echo(7%-3) echo(-7%-3)', '-2\n-1\n1\n-1\n')
        c = self.compare('x=-5 i=0 while i<3 { x=(x-7)%4294967296 i=i+1 } echo(x) echo(x/3) echo(x/-3) echo(x%-7)', '-26\n-8\n8\n-5\n')
        self.assertIn('int64_t mzv_x', c)
        self.assertIn(' % ', c)

    def test_lcg_and_uint64_storage(self):
        self.compare('n=1000 x=123456789 i=0 while i<n { x=(x*1664525+1013904223)%4294967296 i=i+1 } echo(x)')
        c = self.compare('x=4294967297 i=0 while i<3 { x=(x+1)%8589934592 i=i+1 } echo(x)', '4294967300\n')
        self.assertIn('uint64_t mzv_x', c)

    def test_nested_loops_and_invariant_motion(self):
        c = self.compare('x=1 i=0 j=0 while i<4 { j=0 while j<3 { x=(x+(i+1)*(i+2))%4294967296 j=j+1 } i=i+1 } echo(x)', '121\n')
        self.assertIn('mz_invariant_', c)

    def test_branch_constant_propagation_and_dead_code(self):
        c = self.compare('unused=90 x=1 i=0 while i<5 { if i<2 { x=(x+3)%97 } else { x=(x+7)%97 } i=i+1 } if 0 {echo(99)} echo(x)', '28\n')
        self.assertNotIn('mzv_unused', c)
        self.assertNotIn('UINT64_C(99)', c)
        self.compare('echo(1<2) echo(3==4) echo(5>=5)', 'true\nfalse\ntrue\n')

    def test_deterministic_random_modular_loops(self):
        rng = random.Random(731)
        for _ in range(20):
            seed, mul, add, mod = rng.randrange(-100, 101), rng.randrange(1, 20), rng.randrange(-30, 31), rng.choice([7, 97, 65536, 4294967296])
            source = f'x={seed} i=0 while i<13 {{ x=(x*{mul}+({add}))%{mod} i=i+1 }} echo(x)'
            self.compare(source)

    @unittest.skipUnless(BASELINE, 'provide captured baseline emitter')
    def test_unproved_cases_keep_existing_generated_c(self):
        # These are NOT claims of full native/interpreter parity. In particular
        # the legacy double path has known division/float-modulo differences.
        for source in ('x=0.5 i=0 while i<3 {x=(x*3.0+1.0)%4294967296 i=i+1} echo(x)',
                       'echo(9007199254740991*9007199254740991)',
                       'echo(1/0)', 'fn f(n) {return n*2} echo(f(4))',
                       'x=0 while x<3 {x=x+1 continue} echo(x)'):
            after = self.generate(source)
            old = self.root / 'before.c'
            self.command([BASELINE, self.source, old])
            self.assertEqual(after, old.read_text(), source)
        self.compare('x=1.5 echo(x+0.75)', '2.25\n', specialized=False)

    def test_profiles_and_cc_selection(self):
        self.source.write_text('echo(42)\n')
        real = shutil.which('gcc')
        wrapper = self.root / 'record-cc'
        log = self.root / 'flags'
        wrapper.write_text('#!/usr/bin/env python3\nimport sys,os,json\n'
                           'with open(os.environ["FLAG_LOG"],"a") as f: f.write(json.dumps(sys.argv[1:])+"\\n")\n'
                           f'os.execv({real!r}, [{real!r}]+sys.argv[1:])\n')
        wrapper.chmod(0o755)
        env = dict(os.environ, CC=str(wrapper), FLAG_LOG=str(log))
        for profile, optimization in [('debug', '-O0'), ('release', '-O3'), ('portable', '-O3'), ('performance', '-O3')]:
            log.write_text('')
            self.command([CLI, 'build', '--mode', 'native', '--profile', profile, '-o', 'dist/tool'], env=env)
            import json
            calls = [json.loads(line) for line in log.read_text().splitlines()]
            compile_flags = calls[-1]
            self.assertIn(optimization, compile_flags)
            self.assertIn('-ffp-contract=off', compile_flags)
            self.assertEqual('-march=native' in compile_flags, profile == 'performance')
        (self.root / 'mozhi.toml').write_text('[build]\nmode="native"\nprofile="portable"\n')
        self.command([CLI, 'build', '-o', 'dist/tool'], env=env)
        self.command([CLI, 'build', '--profile', 'unknown'], ok=False)
        (self.root / 'mozhi.toml').write_text('[build]\nprofile="turbo"\n')
        self.command([CLI, 'build'], ok=False)

    def test_performance_profile_rejects_cross_target_and_preserves_output(self):
        self.source.write_text('echo(42)\n')
        self.command([CLI, 'build', '--mode', 'native', '-o', 'dist/tool'])
        old = (self.root / 'dist/tool').read_bytes()
        cross = self.root / 'cross-cc'
        import platform
        foreign = 'aarch64' if platform.machine() == 'x86_64' else 'x86_64'
        cross.write_text('#!/bin/sh\necho ' + foreign + '-unknown-linux-gnu\n')
        cross.chmod(0o755)
        r = self.command([CLI, 'build', '--mode', 'native', '--profile', 'performance', '-o', 'dist/tool'],
                         env=dict(os.environ, CC=str(cross)), ok=False)
        self.assertIn('portable', r.stderr)
        self.assertEqual((self.root / 'dist/tool').read_bytes(), old)


if __name__ == '__main__':
    unittest.main(verbosity=2)
