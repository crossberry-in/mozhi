#!/usr/bin/env python3
"""Execute real native standalone and GNU strip regression cases, no publication.
Run on Linux x64 and actual Linux ARM64 CI; host strip handles the native ELF.
"""
import os
from pathlib import Path
import platform
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ.get('MOZHI_311_BIN', ROOT / 'target/release/mz')).resolve()
EXPECTED = b'Hello from ARM64!\n42\n'


def elf_sections(data):
    table = struct.unpack_from('<Q', data, 40)[0]
    count, names_id = struct.unpack_from('<HH', data, 60)
    strings_at, strings_size = struct.unpack_from('<QQ', data, table + names_id * 64 + 24)
    strings = data[strings_at:strings_at + strings_size]
    result = {}
    for i in range(count):
        header = table + i * 64
        name = struct.unpack_from('<I', data, header)[0]
        name = strings[name:strings.index(b'\0', name)].decode()
        offset, size = struct.unpack_from('<QQ', data, header + 24)
        result[name] = (header, offset, size)
    return result


@unittest.skipUnless(platform.system() == 'Linux', 'Linux ELF tests')
class StandaloneTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='mozhi standalone தமிழ் ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / 'hello.mz'
        self.source.write_text('echo("Hello from ARM64!") echo(6*7)')
        self.output = self.root / 'hello'
        self.invoke(BIN, 'build', self.source, '--standalone', '-o', self.output)

    def invoke(self, *args, code=0):
        r = subprocess.run([os.fspath(arg) for arg in args], cwd=self.root, env={'PATH': ''},
                           capture_output=True, timeout=15)
        self.assertEqual(r.returncode, code, r.stderr)
        return r

    def assert_program(self, path, *args):
        r = self.invoke(path, *args)
        self.assertEqual(r.stdout, EXPECTED)
        self.assertEqual(r.stderr, b'')

    def test_direct_entry_without_source_or_cli_argument_parsing(self):
        self.assert_program(self.output)
        self.source.unlink()
        # A malformed project file must not be consulted by program startup.
        (self.root / 'mozhi.toml').write_text('not valid project config')
        self.assert_program(self.output)
        self.assert_program(self.output, '--help')
        self.assert_program(self.output, '--version', 'run', 'absent.mz')
        self.assert_program(self.output, b'\xff')

    @unittest.skipUnless(shutil.which('strip'), 'native GNU strip required')
    def test_strip_all_debug_unneeded_and_repeated_strip(self):
        payload = self.output.read_bytes()
        _, start, size = elf_sections(payload)['.mozhi.mzx']
        original_payload = payload[start:start + size]
        self.source.unlink()
        for flag in ['--strip-all', '--strip-debug', '--strip-unneeded']:
            with self.subTest(flag=flag):
                path = self.root / flag.removeprefix('--')
                shutil.copy2(self.output, path)
                self.invoke(shutil.which('strip'), flag, path)
                self.assert_program(path)
                data = path.read_bytes()
                _, start, size = elf_sections(data)['.mozhi.mzx']
                self.assertEqual(data[start:start + size], original_payload)
                self.invoke(shutil.which('strip'), flag, path)
                self.assert_program(path, '--help')

    @unittest.skipUnless(shutil.which('strip'), 'native GNU strip required')
    def test_stripped_normal_cli_still_builds_standalone(self):
        cli = self.root / 'mz'
        shutil.copy2(BIN, cli)
        self.invoke(shutil.which('strip'), '--strip-all', cli)
        self.assertIn(os.environ.get('MOZHI_EXPECT_VERSION', '3.11.0').encode(), self.invoke(cli, '--version').stdout)
        self.assertIn(b'Usage:', self.invoke(cli, '--help').stdout)
        out = self.root / 'from-stripped-cli'
        self.invoke(cli, 'build', self.source, '--standalone', '-o', out)
        self.source.unlink()
        self.invoke(shutil.which('strip'), '--strip-all', out)
        self.assert_program(out)

    def test_invalid_payload_crc_section_bounds_and_truncated_table(self):
        original = self.output.read_bytes()
        header, offset, _ = elf_sections(original)['.mozhi.mzx']
        cases = []
        bad = bytearray(original)
        bad[offset + 40] ^= 1  # MZX checksum
        cases.append(bad)
        bad = bytearray(original)
        struct.pack_into('<Q', bad, header + 32, (1 << 64) - 1)
        cases.append(bad)
        bad = bytearray(original)
        struct.pack_into('<Q', bad, 40, (1 << 64) - 1)
        cases.append(bad)
        cases.append(original[:-1])
        bad = bytearray(original)
        _, mode_offset, _ = elf_sections(original)['.mozhi.mode']
        struct.pack_into('<I', bad, mode_offset + 12, 0)  # corrupted mode can't become CLI
        cases.append(bad)
        for n, data in enumerate(cases):
            path = self.root / f'corrupt-{n}'
            path.write_bytes(data)
            path.chmod(0o755)
            r = self.invoke(path, '--help', code=1)
            self.assertEqual(r.stdout, b'')
            self.assertIn(b'MZX001', r.stderr)
            self.assertNotIn(b'Usage:', r.stderr)

    @unittest.skipUnless(shutil.which('objcopy'), 'native objcopy required')
    def test_removed_payload_fails_closed_instead_of_cli_fallback(self):
        self.invoke(shutil.which('objcopy'), '--remove-section=.mozhi.mzx', self.output)
        self.source.unlink()
        r = self.invoke(self.output, code=1)
        self.assertEqual(r.stdout, b'')
        self.assertIn(b'.mozhi.mzx section missing', r.stderr)
        self.assertNotIn(b'Usage:', r.stderr)

    def test_host_entry_point_program_headers_and_architecture_preserved(self):
        host = BIN.read_bytes()
        image = self.output.read_bytes()
        self.assertEqual(image[:4], b'\x7fELF')
        self.assertEqual(struct.unpack_from('<H', image, 18)[0],
                         183 if platform.machine() == 'aarch64' else 62)
        self.assertEqual(image[16:40], host[16:40])  # type/machine/entry/phoff
        offset = struct.unpack_from('<Q', host, 32)[0]
        size, count = struct.unpack_from('<HH', host, 54)
        self.assertEqual(image[offset:offset + size*count], host[offset:offset + size*count])
        if shutil.which('readelf'):
            ph = self.invoke(shutil.which('readelf'), '-lW', self.output).stdout
            stack = next(line for line in ph.splitlines() if b'GNU_STACK' in line)
            self.assertIn(b'RW ', stack)
            self.assertNotIn(b'RWE', stack)
            self.assertIn(b'GNU_RELRO', ph)
            self.assertIn(b'BIND_NOW', self.invoke(shutil.which('readelf'), '-dW', self.output).stdout)


if __name__ == '__main__':
    unittest.main(verbosity=2)
