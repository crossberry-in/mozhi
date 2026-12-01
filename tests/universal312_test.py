#!/usr/bin/env python3
"""Native 3.12 package-core CLI tests. No foreign runtime or network required."""
import hashlib
import json
import os
import random
import re
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ.get('MOZHI_312_BIN', ROOT/'target/release/mz')).resolve()


def resign(data):
    data[64:96] = b'\0'*32
    data[64:96] = hashlib.sha256(data).digest()


class UniversalTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='mozhi-312-தமிழ்-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root/'app.mz'
        self.source.write_text('fn add(a,b){return a+b} echo("தமிழ்") echo(add(20,22))')
        self.package = self.root/'app.mzx'
        self.expected = 'தமிழ்\n42\n'.encode()

    def invoke(self, *args, code=0, source=None):
        result = subprocess.run([str(BIN), *map(str,args)], cwd=self.root,
            env={'PATH':''}, input=source, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, code, result.stderr)
        return result

    def build(self):
        self.invoke('build', self.source, '--format', 'mzx', '--mode', 'portable', '-o', self.package)
        return bytearray(self.package.read_bytes())

    def test_offline_universal_help_matches_and_example_executes(self):
        doc=ROOT/'docs/native312/universal.md'
        self.assertEqual(self.invoke('help','universal').stdout,doc.read_bytes())
        pattern=r'```mozhi\n(.*?)\n```\s*Expected output:\s*```text\n(.*?)```'
        examples=re.findall(pattern,doc.read_text(),re.S)
        self.assertEqual(len(examples),1)
        for source,expected in examples:
            self.source.write_text(source)
            for opt in ['-O0','-O1']:
                self.assertEqual(self.invoke('run',self.source,opt).stdout,expected.encode())
                self.invoke('build',self.source,'--format','mzx',opt,'-o',self.package)
                self.assertEqual(self.invoke(self.package).stdout,expected.encode())

    def test_version_exact_and_source_unchanged(self):
        self.assertEqual(self.invoke('--version').stdout,b'Mozhi 3.12.0 (experimental native)\n')
        self.assertEqual(self.invoke('run',self.source).stdout,self.expected)

    def test_build_verify_inspect_run_and_direct_command(self):
        self.build()
        self.assertIn(b'package 2.0',self.invoke('verify',self.package).stdout)
        self.assertIn(b'profile mozhi-native-scalar',self.invoke('inspect',self.package).stdout)
        for args in [('run',self.package),(self.package,),('run',self.package,'-O1')]:
            self.assertEqual(self.invoke(*args).stdout,self.expected)
        self.assertFalse(self.package.stat().st_mode & 0o111)

    def test_deterministic_and_python_sha256_crosscheck(self):
        first=self.build()
        self.assertEqual(first,self.build())
        self.assertEqual(first[:8],b'MZX\0\x02\0\0\0')
        stored=bytes(first[64:96]); first[64:96]=b'\0'*32
        self.assertEqual(hashlib.sha256(first).digest(),stored)
        index=struct.unpack_from('<Q',first,32)[0]
        offset,size=struct.unpack_from('<QQ',first,index+8)
        self.assertEqual(hashlib.sha256(first[offset:offset+size]).digest(),bytes(first[index+24:index+56]))

    def test_independent_digests_across_padding_boundaries(self):
        for size in range(130):
            self.source.write_text('echo("'+('x'*size)+'")')
            data=self.build()
            stored=bytes(data[64:96]);data[64:96]=b'\0'*32
            self.assertEqual(hashlib.sha256(data).digest(),stored)
            self.assertEqual(self.invoke(self.package).stdout,b'x'*size+b'\n')

    def test_legacy_golden_unchanged_and_shorthand(self):
        fixture=ROOT/'tests/fixtures/native311/scalar.mz'
        golden=fixture.with_suffix('.mzx')
        self.invoke('build',fixture,'-o',self.package)
        self.assertEqual(self.package.read_bytes(),golden.read_bytes())
        self.assertEqual(self.invoke(golden).stdout,'6\ntrue\nதமிழ்\n'.encode())

    def test_stdin_package_without_source_file(self):
        self.invoke('build','-','--format','mzx','-o',self.package,source=b'echo(42)')
        self.assertEqual(self.invoke(self.package).stdout,b'42\n')
        self.assertEqual(self.invoke('-',source=b'echo(42)').stdout,b'42\n')

    def test_host_standalone_equivalent_and_source_independent(self):
        self.build()
        exe=self.root/'app'
        self.invoke('build',self.package,'--format','bin','--mode','native','-o',exe)
        self.source.unlink(); self.package.unlink()
        result=subprocess.run([str(exe)],cwd=self.root,env={'PATH':''},capture_output=True,timeout=10)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(result.stdout,self.expected)

    def test_standalone_inspect_and_verify_do_not_execute(self):
        exe=self.root/'app'
        self.invoke('build',self.source,'--format','bin','-o',exe)
        for command in ['verify','inspect']:
            result=self.invoke(command,exe)
            self.assertIn(b'verified standalone ELF',result.stdout)
            self.assertNotIn(self.expected,result.stdout)
        data=bytearray(exe.read_bytes());data[:4]=b'BAD!';exe.write_bytes(data)
        self.invoke('verify',exe,code=1)

    def test_new_manifest_alias_and_ambiguity(self):
        manifest=self.root/'mz.toml'
        manifest.write_text('[project]\nentry="app.mz"\n[build]\nmode="mzx"\n')
        self.invoke('build','--format','mzx','-o',self.package)
        self.assertEqual(self.invoke(self.package).stdout,self.expected)
        (self.root/'mozhi.toml').write_text('[project]\nentry="app.mz"\n')
        self.invoke('build','--format','mzx','-o',self.package,code=1)
        # Explicit input bypasses ambiguous or unsupported project configuration.
        self.assertEqual(self.invoke('run',self.source).stdout,self.expected)

    def test_original_standalone_flag_preserved(self):
        exe=self.root/'old-path'
        self.invoke('build',self.source,'--standalone','-o',exe)
        result=subprocess.run([str(exe)],env={'PATH':''},capture_output=True,timeout=10)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(result.stdout,self.expected)

    def test_unsupported_modes_targets_fail_without_outputs(self):
        cases=[['--format','all'],['--format','mzx','--mode','both'],
               ['--format','mzx','--mode','native'],['--format','mzx','--target','x86_64-linux'],
               ['--format','bin','--mode','portable'],['--format','bin','--target','all'],
               ['--mode','portable'],['--format','zip'],['--format','mzx','--standalone'],
               ['--format','mzx','--format','mzx'],['--format']]
        for args in cases:
            with self.subTest(args=args):
                self.invoke('build',self.source,*args,'-o',self.package,code=1)
                self.assertFalse(self.package.exists())

    def test_corruption_never_executes(self):
        data=self.build()
        for offset in [0,4,12,16,28,50,64,100,len(data)-1]:
            bad=bytearray(data);bad[offset]^=0x80;self.package.write_bytes(bad)
            r=self.invoke(self.package,code=1)
            self.assertEqual(r.stdout,b'')
        self.package.write_bytes(data+b'trailing')
        self.assertEqual(self.invoke(self.package,code=1).stdout,b'')

    def test_rehashed_structural_attacks(self):
        data=self.build();index=struct.unpack_from('<Q',data,32)[0]
        for offset,value in [(24,0xffffffff),(28,2),(32,0),(40,0),(48,1),
                             (index,99),(index+4,5),(index+8,0),(index+16,0)]:
            with self.subTest(offset=offset):
                bad=bytearray(data);struct.pack_into('<I',bad,offset,value);resign(bad)
                self.package.write_bytes(bad)
                self.assertEqual(self.invoke(self.package,code=1).stdout,b'')

    def test_rehashed_corrupt_mir_still_rejected(self):
        data=self.build();index=struct.unpack_from('<Q',data,32)[0]
        offset=struct.unpack_from('<Q',data,40)[0]
        data[-4:]=struct.pack('<I',999)
        data[index+24:index+56]=hashlib.sha256(data[offset:]).digest();resign(data)
        self.package.write_bytes(data)
        self.assertEqual(self.invoke(self.package,code=1).stdout,b'')

    def test_seeded_package_mutations_never_panic_or_execute(self):
        data=self.build();rng=random.Random(312)
        for case in range(300):
            bad=bytearray(data)
            for _ in range(rng.randrange(1,6)):
                offset=rng.randrange(len(bad));bad[offset]^=1<<rng.randrange(8)
            if case%2==0:resign(bad)
            self.package.write_bytes(bad)
            result=subprocess.run([str(BIN),'verify',str(self.package)],cwd=self.root,
                env={'PATH':''},capture_output=True,timeout=3)
            self.assertIn(result.returncode,(0,1),result.stderr)
            self.assertNotIn(self.expected,result.stdout)

    def test_resource_limits_and_json_error_envelope(self):
        self.build()
        denied=self.invoke('run',self.package,'--deny-output',code=1)
        self.assertIn(b'denied',denied.stderr)
        self.invoke('run',self.package,'--fuel','0',code=1)
        self.package.write_bytes(b'MZX\0\x02\0invalid')
        result=self.invoke('--json',self.package,code=1)
        self.assertIn('PKG001',json.loads(result.stderr)['error'])

    def test_output_cannot_clobber_input_or_symlink(self):
        original=self.source.read_bytes()
        self.invoke('build',self.source,'--format','mzx','-o',self.source,code=1)
        self.assertEqual(self.source.read_bytes(),original)
        self.package.symlink_to(self.source)
        self.invoke('build',self.source,'--format','mzx','-o',self.package,code=1)
        self.assertEqual(self.source.read_bytes(),original)

    def test_project_and_unsupported_foreign_inputs_fail_honestly(self):
        (self.root/'mozhi.toml').write_text('[project]\nentry="app.mz"\n')
        self.invoke('build','--format','mzx','--mode','portable','-o',self.package)
        self.assertEqual(self.invoke(self.package).stdout,self.expected)
        self.package.unlink()
        self.source.write_text('import foreign "math.c" as math; echo(math.add(1,2))')
        self.invoke('build',self.source,'--format','mzx','-o',self.package,code=1)
        self.assertFalse(self.package.exists())


if __name__=='__main__':
    unittest.main(verbosity=2)
