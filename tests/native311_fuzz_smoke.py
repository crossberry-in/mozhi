#!/usr/bin/env python3
"""Bounded seeded mutation smoke runner. NOT coverage-guided fuzz certification.
Valid-checksum MZX mutations reach parsing and MIR verification. Source mutations
reach lexing/parsing/lowering. No mutated input is executed; each subprocess has a
2s timeout. Keep any crashes as minimized fixtures before changing the seed.
"""
import argparse
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import zlib


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--binary', type=Path, required=True)
    ap.add_argument('--cases', type=int, default=1000)
    ap.add_argument('--seed', type=int, default=311)
    a = ap.parse_args()
    if not 1 <= a.cases <= 100000:
        ap.error('cases must be 1..100000')
    binary, rng = a.binary.resolve(), random.Random(a.seed)
    with tempfile.TemporaryDirectory(prefix='mozhi-mutation-') as tmp:
        p = Path(tmp)
        source, artifact, mutated = p / 'seed.mz', p / 'seed.mzx', p / 'mutated.mzx'
        seed_source = b'fn twice(n){return n*2} x=0 while x<10 {x=x+1} echo(twice(x))'
        source.write_bytes(seed_source)
        subprocess.run([str(binary), 'build', str(source), '-o', str(artifact)], check=True, capture_output=True)
        seed = artifact.read_bytes()
        accepted = 0
        for case in range(a.cases):
            is_mzx = case % 2 == 0
            b = bytearray(seed if is_mzx else seed_source)
            for _ in range(rng.randrange(1, 8)):
                action = rng.randrange(3)
                if action == 0 and b:
                    b[rng.randrange(len(b))] ^= 1 << rng.randrange(8)
                elif action == 1 and b:
                    del b[rng.randrange(len(b))]
                else:
                    b.insert(rng.randrange(len(b)+1), rng.randrange(256))
            if is_mzx and len(b) >= 72:
                b[40:44] = b'\0'*4
                struct.pack_into('<I', b, 40, zlib.crc32(b))
            path = mutated if is_mzx else source
            path.write_bytes(b)
            r = subprocess.run([str(binary), 'verify' if is_mzx else 'check', str(path)],
                               capture_output=True, timeout=2, env={'PATH': ''})
            if r.returncode not in (0, 1):
                raise RuntimeError(f'CRASH: seed={a.seed} case={case} bytes={b.hex()} stderr={r.stderr!r}')
            accepted += r.returncode == 0
        print(f'{a.cases} bounded mutation cases completed; {accepted} valid inputs; seed={a.seed}; not coverage-guided')


if __name__ == '__main__':
    main()
