#!/usr/bin/env python3
"""Native 3.11 development tests. No builds/downloads/publication in this runner.
Build first: cargo build --offline -p mozhi -p mozhi-engine
"""
import concurrent.futures
import ctypes
import json
import os
import platform
from pathlib import Path
import random
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ.get('MOZHI_311_BIN', ROOT / 'target/debug/mz')).resolve()
LIB = Path(os.environ.get('MOZHI_311_LIB', BIN.parent / 'libmozhi_engine.so')).resolve()
REFERENCE = Path(os.environ.get('MOZHI_BIN', ROOT / 'interpreter/build/mozhi')).resolve()


class NativeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='mozhi 311 தமிழ் ')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.source = self.root / 'hello தமிழ்.mz'
        self.artifact = self.root / 'hello.mzx'

    def invoke(self, *args, ok=True, env=None):
        r = subprocess.run([str(BIN), *map(str, args)], capture_output=True,
                           timeout=15, env=env)
        if ok:
            self.assertEqual(r.returncode, 0, r.stderr.decode(errors='replace'))
        else:
            self.assertNotEqual(r.returncode, 0)
        return r

    def build(self, source, standalone=False):
        self.source.write_text(source)
        out = self.root / ('standalone' if standalone else 'hello.mzx')
        self.invoke('build', self.source, '-o', out, *(['--standalone'] if standalone else []))
        return out

    def test_native_version_and_help(self):
        expected = os.environ.get('MOZHI_EXPECT_VERSION', '3.11.0')
        self.assertEqual(f'Mozhi {expected} (experimental native)\n'.encode(), self.invoke('--version').stdout)
        self.assertIn(b'EXPERIMENTAL', self.invoke('--help').stdout)
        self.assertEqual(BIN.read_bytes()[:4], b'\x7fELF')

    def test_source_mzx_and_standalone_without_node_or_compiler(self):
        source = 'fn fib(n) { if n<2 {return n} return fib(n-1)+fib(n-2) } echo(fib(10)) echo("வணக்கம்")'
        self.source.write_text(source)
        expected = '55\nவணக்கம்\n'.encode()
        self.assertEqual(self.invoke('run', self.source, env={'PATH': ''}).stdout, expected)
        mzx = self.build(source)
        self.assertEqual(self.invoke('run', mzx, env={'PATH': ''}).stdout, expected)
        standalone = self.build(source, standalone=True)
        self.source.unlink()
        self.artifact.unlink()
        r = subprocess.run([str(standalone)], capture_output=True, env={'PATH': ''}, timeout=10)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout, expected)
        self.assertTrue(standalone.stat().st_mode & 0o111)

    def test_no_source_payload_and_determinism(self):
        a = self.build('# secret source comment NOT_FOR_PUBLICATION\necho(123456)').read_bytes()
        b = self.build('# other comment\necho(123456)').read_bytes()
        self.assertEqual(a, b)
        self.assertNotIn(b'NOT_FOR_PUBLICATION', a)
        self.assertNotIn(b'echo(123456)', a)
        self.assertEqual(a[:4], b'MZX\0')
        self.invoke('verify', self.artifact)
        self.assertIn(b'functions 1', self.invoke('inspect', self.artifact).stdout)

    def test_versioned_golden_fixture(self):
        fixture = ROOT / 'tests/fixtures/native311/scalar.mz'
        golden = fixture.with_suffix('.mzx')
        self.invoke('build', fixture, '-o', self.artifact)
        self.assertEqual(self.artifact.read_bytes(), golden.read_bytes())
        self.invoke('verify', golden)
        self.assertEqual(self.invoke('run', golden).stdout, '6\ntrue\nதமிழ்\n'.encode())

    def test_precise_integer_semantics(self):
        p = self.build('echo(-7/3) echo(-7%3) echo(9007199254740993-0) echo(-9223372036854775808%-1)')
        self.assertEqual(self.invoke('run', p).stdout, b'-2\n-1\n9007199254740993\n0\n')

    @unittest.skipUnless(REFERENCE.exists(), 'C reference binary unavailable')
    def test_float_display_overflow_and_signed_zero_match_reference(self):
        self.source.write_text('echo(1.0) echo(-0.0) echo(1.23456789012345) '
                               'echo(9223372036854775807+1) echo(1.0/3.0)')
        r = subprocess.run([str(REFERENCE), str(self.source)], capture_output=True,
                           env={**os.environ, 'MOZHI_NO_AI': '1'}, timeout=5)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.invoke('run', self.source).stdout, r.stdout)

    def test_c_style_for_continue_break_nested_and_scope(self):
        source = 'total=0 for i=0; i<6; i+=1 {if i==2 {continue} if i==5 {break} for j=0; j<2; j+=1 {total+=i}} echo(total)'
        self.source.write_text(source)
        for opt in ['-O0','-O1']:
            self.assertEqual(self.invoke('run',self.source,opt).stdout,b'16\n')
        if REFERENCE.exists():
            ref=subprocess.run([str(REFERENCE),str(self.source)],capture_output=True,
                               timeout=5,env={**os.environ,'MOZHI_NO_AI':'1'})
            self.assertEqual(ref.returncode,0,ref.stderr)
            self.assertEqual(ref.stdout,b'16\n')
        self.source.write_text('i=0 for ; i<3; {i+=1 continue} echo(i) for ;; {break}')
        self.assertEqual(self.invoke('run',self.source).stdout,b'3\n')
        for source in ['for i=0; i<2; i+=1 {} echo(i)', 'for ;1; {}',
                       'for x in [1] {}', 'for i=0 i<2 i+=1 {}']:
            self.source.write_text(source)
            self.invoke('check',self.source,ok=False)
        self.source.write_text('for ;; {}')
        self.assertIn(b'fuel',self.invoke('run',self.source,'--fuel','5',ok=False).stderr)

    def test_else_if_execution_type_errors_and_chain_limit(self):
        source = 'fn choose(n){if n<0{return -1} else if n==0{return 0} else if n<10{return 1} else{return 2}} echo(choose(-1)) echo(choose(0)) echo(choose(5)) echo(choose(12))'
        for opt in ['-O0', '-O1']:
            self.source.write_text(source)
            self.assertEqual(self.invoke('run', self.source, opt).stdout, b'-1\n0\n1\n2\n')
        for bad in ['if true {} else if {}', 'if true {} else if true {echo(missing)}',
                    'if false {} else ' + 'if false {} else '*100 + '{}']:
            self.source.write_text(bad)
            self.invoke('check', self.source, ok=False)
        self.source.write_text('echo(!1)')
        self.invoke('check', self.source, ok=False)

    @unittest.skipUnless(REFERENCE.exists(), 'C reference binary unavailable')
    def test_native_integer_fast_path_edges_match_c_and_float_helpers(self):
        # Includes overflow, float guards, integer precision, signed comparison,
        # and destination/source aliasing through compound assignments.
        statements = ['x=9223372036854775807 x=x+1 echo(x)',
                      'x=(-9223372036854775807-1) x=x-1 echo(x)',
                      'x=3037000500 x=x*3037000500 echo(x)',
                      'echo(0.0/1.0<0) echo(1.5+2) echo(2*1.5)']
        for a,b in [(-9223372036854775808,9223372036854775807),
                    (9007199254740993,9007199254740992),(-1,0),(0,0),(8,-5)]:
            for op in ['+','-','*','==','!=','<','<=','>','>=']:
                left = '(-9223372036854775807-1)' if a == -(1<<63) else str(a)
                right = '(-9223372036854775807-1)' if b == -(1<<63) else str(b)
                statements.append(f'echo(({left}){op}({right}))')
        for line in statements:
            self.source.write_text(line)
            ref = subprocess.run([str(REFERENCE),str(self.source)],capture_output=True,
                                 timeout=5,env={**os.environ,'MOZHI_NO_AI':'1'})
            self.assertEqual(ref.returncode,0,ref.stderr)
            for opt in ['-O0','-O1']:
                self.assertEqual(self.invoke('run',self.source,opt).stdout,ref.stdout,line)

    def test_short_circuit_and_control_flow(self):
        p = self.build('echo(false and (1/0>0)) echo(true or (1/0>0)) x=0 y=0 while x<10 {x=x+1 if x==3 {continue} if x==8 {break} y=y+x} echo(y)')
        self.assertEqual(self.invoke('run', p).stdout, b'false\ntrue\n25\n')

    def test_mutual_recursion_and_unused_function_laziness(self):
        p = self.build('fn a(n){if n<1{return 0} return b(n-1)+1} fn b(n){if n<1{return 0} return a(n-1)+1} fn unused(){return 1/0} echo(a(20))')
        r = self.invoke('run', p, '--stats')
        self.assertEqual(r.stdout, b'20\n')
        self.assertIn(b'function=3 state=Uncompiled compilations=0', r.stderr)
        self.assertEqual(r.stderr.count(b'compilations=1'), 3)

    def test_maximum_arity_and_page_probed_stack_frames(self):
        params = ','.join(f'a{i}' for i in range(32))
        values = ','.join(str(i+1) for i in range(32))
        total = '+'.join(f'a{i}' for i in range(32))
        p = self.build(f'fn sum({params}){{return {total}}} echo(sum({values}))')
        self.assertEqual(self.invoke('run', p).stdout, b'528\n')
        p = self.build(' '.join(f'let x{i}={i}' for i in range(124)) + ' echo(x123)')
        self.assertEqual(self.invoke('run', p).stdout, b'123\n')

    def test_operand_and_argument_evaluation_order(self):
        p = self.build('fn first(a,b){return a} x=1 echo(x+(x=2)) x=1 echo(first(x,x=2))')
        self.assertEqual(self.invoke('run', p).stdout, b'3\n1\n')

    def test_optimized_unoptimized_and_verified_artifacts_agree(self):
        self.source.write_text('x=1 if true {x=x+1} else {echo(1/0)} echo(x)')
        self.assertEqual(self.invoke('run', self.source, '-O0').stdout,
                         self.invoke('run', self.source, '-O1').stdout)
        self.invoke('build', self.source, '-o', self.artifact, '-O1')
        self.invoke('verify', self.artifact)
        self.assertEqual(self.invoke('run', self.artifact).stdout, b'2\n')

    def test_project_build_and_run_use_single_toml_mode(self):
        self.source.write_text('echo(42)')
        (self.root / 'mozhi.toml').write_text(
            f'[project]\nentry="{self.source.name}"\n'
            '[build]\nmode="standalone"\noutput="dist/my tool"\nopt_level=1\n')
        for command in ['build', 'run']:
            r = subprocess.run([str(BIN), command], cwd=self.root,
                               capture_output=True, timeout=5)
            self.assertEqual(r.returncode, 0, r.stderr)
            if command == 'run':
                self.assertEqual(r.stdout, b'42\n')
        artifact = self.root / 'dist/my tool'
        r = subprocess.run([str(artifact)], capture_output=True, env={'PATH': ''})
        self.assertEqual(r.stdout, b'42\n')

    @unittest.skipUnless(platform.system() == 'Linux' and platform.machine() in ('x86_64', 'aarch64'),
                         'Linux seccomp syscall ABI required')
    def test_executable_memory_denial_fails_closed_without_fallback(self):
        # Real kernel denial, not an environment switch or a mock allocator.
        # Install only in the child. Leave ELF loader mmap permissions intact;
        # reject mprotect(PROT_EXEC), which the JIT must use to finalize code.
        class Filter(ctypes.Structure):
            _fields_ = [('code', ctypes.c_ushort), ('jt', ctypes.c_ubyte),
                        ('jf', ctypes.c_ubyte), ('k', ctypes.c_uint)]
        class Program(ctypes.Structure):
            _fields_ = [('len', ctypes.c_ushort), ('filter', ctypes.POINTER(Filter))]
        syscall = 10 if platform.machine() == 'x86_64' else 226
        filters = (Filter * 7)(
            Filter(0x20, 0, 0, 0),  # load syscall number
            Filter(0x15, 1, 0, syscall),
            Filter(0x06, 0, 0, 0x7fff0000),  # ALLOW
            Filter(0x20, 0, 0, 32),  # low u32 of args[2] (protection)
            Filter(0x45, 0, 1, 4),  # JSET PROT_EXEC
            Filter(0x06, 0, 0, 0x00050001),  # ERRNO EPERM
            Filter(0x06, 0, 0, 0x7fff0000))
        program = Program(len(filters), filters)
        libc = ctypes.CDLL(None, use_errno=True)
        def restrict():
            if libc.prctl(38, 1, 0, 0, 0) or libc.prctl(22, 2, ctypes.byref(program), 0, 0):
                raise OSError(ctypes.get_errno(), 'seccomp setup failed')
        p = self.build('echo(42)')
        try:
            verified = subprocess.run([str(BIN), 'verify', str(p)], preexec_fn=restrict,
                                      capture_output=True, timeout=5)
        except subprocess.SubprocessError as e:
            self.skipTest(f'child seccomp setup not permitted: {e}')
        self.assertEqual(verified.returncode, 0, verified.stderr)
        for command in [[str(BIN), 'run', str(p)], [str(BIN), 'run', str(self.source)]]:
            result = subprocess.run(command, preexec_fn=restrict, capture_output=True,
                                    timeout=5, env={'PATH': ''})
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertEqual(result.stdout, b'')
            self.assertIn(b'executable memory prohibited', result.stderr)

    def test_runtime_limits_and_errors(self):
        for text, marker, flags in [
            ('echo(1/0)', b'Division by zero', []),
            ('while true {}', b'fuel', ['--fuel', '5']),
            ('fn f(n){return f(n+1)} echo(f(0))', b'depth', []),
            ('echo(1)', b'capability', ['--deny-output']),
            ('echo(1.5%1.0)', b'floating remainder unsupported', []),
        ]:
            p = self.build(text)
            self.assertIn(marker, self.invoke('run', p, *flags, ok=False).stderr)

    def test_unsupported_features_do_not_silently_disappear(self):
        for s in ['import math', 'enum E { A }', 'x=[1,2]', 'fn f(x=1){return x}',
                  'const a=1 a=2', 'x=1 x=true', 'fn f(){} echo(f())', 'fn outer(){fn inner(){return 1}}']:
            self.source.write_text(s)
            self.invoke('check', self.source, ok=False)

    def test_output_cannot_overwrite_input_or_follow_symlink(self):
        self.source.write_text('echo(42)')
        before = self.source.read_bytes()
        self.invoke('build', self.source, '-o', self.source, ok=False)
        self.assertEqual(self.source.read_bytes(), before)
        link = self.root / 'link.mzx'
        link.symlink_to(self.source)
        self.invoke('build', self.source, '-o', link, ok=False)
        self.assertEqual(self.source.read_bytes(), before)
        self.assertEqual(list(self.root.glob('.mz-write-*')), [])

    def test_json_diagnostics_and_invalid_cli(self):
        r = self.invoke('--json', 'run', self.root / 'missing "name.mz', ok=False)
        self.assertTrue(json.loads(r.stderr)['experimental'])
        for args in [('run',), ('build', self.source, '-o'), ('frobnicate',), ('build', self.source, '--native')]:
            self.invoke(*args, ok=False)

    def test_invalid_utf8_arguments_do_not_panic(self):
        r = subprocess.run([os.fsencode(BIN), b'run', b'\xff'], capture_output=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn(b'UTF-8', r.stderr)
        self.assertNotIn(b'panicked', r.stderr)

    def test_every_truncation_and_rechecksummed_mutations(self):
        data = self.build('echo(42)').read_bytes()
        for n in range(len(data)):
            self.artifact.write_bytes(data[:n])
            self.invoke('verify', self.artifact, ok=False)
        # Exercise semantic parsing beyond the checksum, not just random headers.
        for i in range(72, len(data)):
            b = bytearray(data)
            b[i] ^= 0xff
            b[40:44] = b'\0' * 4
            struct.pack_into('<I', b, 40, zlib.crc32(b))
            self.artifact.write_bytes(b)
            r = subprocess.run([str(BIN), 'verify', str(self.artifact)], capture_output=True, timeout=2)
            self.assertIn(r.returncode, (0, 1), (i, r.stderr))

    def test_corrupt_embedded_payload_rejected(self):
        p = self.build('echo(42)', standalone=True)
        b = bytearray(p.read_bytes())
        payload = b.rfind(b'MZX\0')
        self.assertGreater(payload, 0)
        b[payload + 40] ^= 1  # invalidate MZX CRC, not executable instructions
        p.write_bytes(b)
        r = subprocess.run([str(p)], capture_output=True, timeout=3)
        self.assertEqual(r.returncode, 1)
        self.assertIn(b'standalone embedded program invalid', r.stderr)
        self.assertNotIn(b'Usage:', r.stdout + r.stderr)

    def test_lcg_integer_regression(self):
        n = 20000
        x = 123456789
        for _ in range(n):
            x = (x * 1664525 + 1013904223) % 4294967296
        p = self.build(f'x=123456789 i=0 while i<{n} {{x=(x*1664525+1013904223)%4294967296 i=i+1}} echo(x)')
        self.assertEqual(self.invoke('run', p).stdout, f'{x}\n'.encode())

    @unittest.skipUnless(REFERENCE.exists(), 'C reference binary unavailable')
    def test_random_integer_differential_against_c_interpreter(self):
        rng = random.Random(311)
        lines = []
        for _ in range(100):
            a, b = rng.randrange(-10**12, 10**12), rng.randrange(1, 100000)
            for op in ['+', '-', '*', '/', '%', '<', '>=']:
                lines.append(f'echo({a} {op} {b})')
        # Split to respect static slot budget; identical source for both engines.
        for start in range(0, len(lines), 20):
            self.source.write_text('\n'.join(lines[start:start+20]))
            r = subprocess.run([str(REFERENCE), str(self.source)], capture_output=True,
                               env={**os.environ, 'MOZHI_NO_AI': '1'}, timeout=5)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.invoke('run', self.source).stdout, r.stdout)

    @unittest.skipUnless(LIB.exists(), 'build mozhi-engine cdylib first')
    def test_shared_runtime_matches_embedded_with_concurrent_runs(self):
        data = self.build('echo(9007199254740993-0) echo("தமிழ்")').read_bytes()
        lib = ctypes.CDLL(str(LIB))
        lib.mz_runtime_abi_version.restype = ctypes.c_uint32
        self.assertEqual(lib.mz_runtime_abi_version(), 1)
        lib.mz_runtime_new.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t]
        lib.mz_runtime_new.restype = ctypes.c_void_p
        lib.mz_runtime_run.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                      ctypes.POINTER(ctypes.c_size_t), ctypes.c_void_p, ctypes.c_size_t]
        lib.mz_runtime_free.argtypes = [ctypes.c_void_p]
        error = ctypes.create_string_buffer(512)
        h = lib.mz_runtime_new(data, len(data), error, len(error))
        self.assertTrue(h, error.value)
        try:
            def invoke(_):
                out, err = ctypes.create_string_buffer(1024), ctypes.create_string_buffer(512)
                needed = ctypes.c_size_t()
                rc = lib.mz_runtime_run(h, out, len(out), ctypes.byref(needed), err, len(err))
                self.assertEqual(rc, 0, err.value)
                return out.raw[:needed.value]
            with concurrent.futures.ThreadPoolExecutor(8) as pool:
                results = list(pool.map(invoke, range(32)))
            expected = self.invoke('run', self.artifact).stdout
            self.assertEqual(results, [expected] * 32)
            needed = ctypes.c_size_t()
            self.assertEqual(lib.mz_runtime_run(h, None, 0, ctypes.byref(needed), error, len(error)), 2)
            self.assertEqual(needed.value, len(expected))
        finally:
            lib.mz_runtime_free(h)


if __name__ == '__main__':
    unittest.main(verbosity=2)
