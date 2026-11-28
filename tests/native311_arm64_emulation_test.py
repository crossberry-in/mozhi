#!/usr/bin/env python3
"""Independent Unicorn execution of emitted AArch64 fixture functions.
NOT native ARM hardware, NOT a performance benchmark, NOT an execution fallback.
Export fixtures with cargo run -p mozhi-backend-native --example arm64_integer_probe
-- <fresh-dir>, then set MOZHI_ARM64_FIXTURES. Test-only dependency: unicorn 2.1.4.
"""
import math
import os
from pathlib import Path
import struct
import unittest

try:
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm64_const import (UC_ARM64_REG_X0, UC_ARM64_REG_X1,
        UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X19, UC_ARM64_REG_X20,
        UC_ARM64_REG_X21, UC_ARM64_REG_X29, UC_ARM64_REG_X30,
        UC_ARM64_REG_SP, UC_ARM64_REG_PC)
except ImportError:
    Uc = None

MASK = (1 << 64) - 1
OPS = ['Add', 'Sub', 'Mul', 'Div', 'Rem', 'Eq', 'Ne', 'Lt', 'Le', 'Gt', 'Ge']


def signed(bits):
    return bits if bits < 1 << 63 else bits - (1 << 64)


def integer(n):
    return (n & MASK, 0)


def floating(n):
    return (struct.unpack('<Q', struct.pack('<d', n))[0], 1)


def number(v):
    return signed(v[0]) if v[1] == 0 else struct.unpack('<d', struct.pack('<Q', v[0]))[0]


def oracle(op, a, b):
    x, y = number(a), number(b)
    ints = a[1] == b[1] == 0
    if op in OPS[5:]:
        # Mixed numeric semantics convert BOTH operands to binary64.
        if not ints:
            x, y = float(x), float(y)
        return (int({'Eq': lambda: x == y, 'Ne': lambda: x != y,
                     'Lt': lambda: x < y, 'Le': lambda: x <= y,
                     'Gt': lambda: x > y, 'Ge': lambda: x >= y}[op]()), 2)
    if op in ['Div', 'Rem'] and y == 0:
        return None
    if ints:
        if op == 'Add': n = x + y
        elif op == 'Sub': n = x - y
        elif op == 'Mul': n = x * y
        else:
            q = (abs(x) // abs(y)) * (-1 if (x < 0) != (y < 0) else 1)
            n = q if op == 'Div' else x - q * y
        if -(1 << 63) <= n < 1 << 63:
            return integer(n)
    if op == 'Rem':
        return None
    x, y = float(x), float(y)
    return floating({'Add': lambda: x + y, 'Sub': lambda: x - y,
                     'Mul': lambda: x * y, 'Div': lambda: x / y}[op]())


@unittest.skipUnless(Uc is not None and os.environ.get('MOZHI_ARM64_FIXTURES'),
                     'requires test-only Unicorn and MOZHI_ARM64_FIXTURES')
class Arm64EmulationTests(unittest.TestCase):
    def test_native_instruction_results_guards_helpers_aliases_and_abi(self):
        root = Path(os.environ['MOZHI_ARM64_FIXTURES'])
        fixtures = sorted(root.glob('*.bin'))
        self.assertEqual(len(fixtures), 32)
        values = [integer(n) for n in [-(1 << 63), -(1 << 63) + 1, -3037000500,
            -3037000499, -2, -1, 0, 1, 2, 3037000499, 3037000500,
            (1 << 53) + 1, (1 << 63) - 2, (1 << 63) - 1]]
        values += [floating(n) for n in [-0.0, 0.0, -1.5, 1.5,
                                        float('inf'), -float('inf'), float('nan')]]
        executions = 0
        for path in fixtures:
            op, alias = path.stem.split('-')
            code = path.read_bytes()
            uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
            uc.mem_map(0x100000, 0x10000)
            uc.mem_write(0x100000, code)
            uc.mem_map(0x200000, 0x10000)
            uc.mem_map(0x300000, 0x20000)
            state = {}
            def read(address):
                return struct.unpack('<QQ', uc.mem_read(address, 16))
            def hook(uc, address, size, unused):
                if address == 0x202000:
                    uc.emu_stop()
                    return
                if not 0x200000 <= address < 0x202000:
                    return
                if address == 0x201500:  # unmodified tick call
                    state['ticks'] += 1
                    self.assertEqual(uc.reg_read(UC_ARM64_REG_X0), 0x300200)
                    uc.reg_write(UC_ARM64_REG_X0, 1)
                elif address == 0x201300:  # capture Bool print argument
                    state['printed'] = read(uc.reg_read(UC_ARM64_REG_X1))
                    uc.reg_write(UC_ARM64_REG_X0, 1)
                else:
                    self.assertEqual(address, 0x200000 + OPS.index(op) * 0x100)
                    self.assertEqual(uc.reg_read(UC_ARM64_REG_X0), 0x300200)
                    a = read(uc.reg_read(UC_ARM64_REG_X1))
                    b = read(uc.reg_read(UC_ARM64_REG_X2))
                    # A fallback must still see original operands, including aliases.
                    self.assertEqual((a, b), (state['a'], state['b']))
                    state['binary_helpers'] += 1
                    result = oracle(op, a, b)
                    if result is not None:
                        uc.mem_write(uc.reg_read(UC_ARM64_REG_X3), struct.pack('<QQ', *result))
                    uc.reg_write(UC_ARM64_REG_X0, int(result is not None))
                uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_X30))
            uc.hook_add(UC_HOOK_CODE, hook)
            for a in values:
                for b in values:
                    rhs = a if alias in ['all', 'same_input'] else b
                    state.update(a=a, b=rhs, ticks=0, binary_helpers=0, printed=None)
                    uc.mem_write(0x300000, struct.pack('<QQQQ', *a, *b))
                    uc.mem_write(0x300100, bytes([0xa5]) * 16)
                    for reg, val in [(UC_ARM64_REG_X0, 0x300200),
                        (UC_ARM64_REG_X1, 0x300000), (UC_ARM64_REG_X2, 0x300100),
                        (UC_ARM64_REG_X19, 0x1234), (UC_ARM64_REG_X20, 0x5678),
                        (UC_ARM64_REG_X21, 0x9abc), (UC_ARM64_REG_X29, 0xdef0),
                        (UC_ARM64_REG_X30, 0x202000), (UC_ARM64_REG_SP, 0x310000)]:
                        uc.reg_write(reg, val)
                    uc.emu_start(0x100000, 0x202004, count=2000)
                    expected = oracle(op, a, rhs)
                    label = (path.name, a, rhs)
                    self.assertEqual(uc.reg_read(UC_ARM64_REG_PC), 0x202000, label)
                    self.assertEqual(uc.reg_read(UC_ARM64_REG_X0), int(expected is not None), label)
                    self.assertEqual(state['ticks'], 1, label)
                    is_fast = (op not in ['Div', 'Rem'] and a[1] == rhs[1] == 0
                               and expected is not None and expected[1] != 1)
                    self.assertEqual(state['binary_helpers'],
                        0 if is_fast and not os.environ.get('MOZHI_ARM64_HELPER_BASELINE') else 1, label)
                    if expected is not None:
                        actual = state['printed'] if op in OPS[5:] else read(0x300100)
                        if expected[1] == 1 and math.isnan(number(expected)):
                            self.assertEqual(actual[1], 1, label)
                            self.assertTrue(math.isnan(number(actual)), label)
                        else:
                            self.assertEqual(actual, expected, label)
                    for reg, val in [(UC_ARM64_REG_X19, 0x1234), (UC_ARM64_REG_X20, 0x5678),
                        (UC_ARM64_REG_X21, 0x9abc), (UC_ARM64_REG_X29, 0xdef0),
                        (UC_ARM64_REG_SP, 0x310000)]:
                        self.assertEqual(uc.reg_read(reg), val, label)
                    executions += 1
        print(f'{executions} AArch64 emulated executions verified; NOT native hardware or timings')


if __name__ == '__main__':
    unittest.main(verbosity=2)
