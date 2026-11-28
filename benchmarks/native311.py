#!/usr/bin/env python3
"""Verified native 3.11 baseline, NOT a performance/parity claim.
CLI C/Rust/MZX samples all include process startup/output and exclude build time.
Rust example separately measures in-process first JIT and retained-code warm runs.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import random
import statistics
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def invoke(command, expected=None):
    start = time.perf_counter()
    r = subprocess.run(list(map(str, command)), capture_output=True, timeout=60)
    elapsed = time.perf_counter() - start
    if r.returncode or (expected is not None and r.stdout != expected):
        raise RuntimeError(f'failed/output mismatch: {command}: {r.returncode} {r.stdout!r} {r.stderr!r}')
    return elapsed, r.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--binary', type=Path, default=ROOT / 'target/release/mz')
    ap.add_argument('--runner', type=Path, default=ROOT / 'target/release/examples/native311_bench')
    ap.add_argument('--rustc', default='rustc')
    ap.add_argument('--cc', default='cc')
    ap.add_argument('--iterations', type=int, default=20000)
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--samples', type=int, default=5)
    a = ap.parse_args()
    if not 1 <= a.iterations <= 1_000_000 or not 1 <= a.samples <= 100 or a.output.exists():
        ap.error('requires 1..1000000 iterations, 1..100 samples and a fresh output path')
    a.binary, a.runner = a.binary.resolve(), a.runner.resolve()
    # Independent Python integer oracle; not an output used by timed programs.
    x = 123456789
    for _ in range(a.iterations):
        x = (1664525 * x + 1013904223) % 4294967296
    expected = f'{x}\n'.encode()
    with tempfile.TemporaryDirectory(prefix='mozhi-native-bench-') as tmp:
        p = Path(tmp)
        (p / 'main.mz').write_text(f'x=123456789 i=0 while i<{a.iterations} {{x=(x*1664525+1013904223)%4294967296 i=i+1}} echo(x)')
        (p / 'main.c').write_text('#include <stdint.h>\n#include <stdio.h>\nint main(void){uint32_t x=123456789;'
                                 f'for(uint32_t i=0;i<{a.iterations};++i)x=x*1664525u+1013904223u;'
                                 'printf("%u\\n",x);return 0;}')
        (p / 'main.rs').write_text(f'fn main(){{let mut x=123456789u32;for _ in 0..{a.iterations}u32{{x=x.wrapping_mul(1664525).wrapping_add(1013904223);}}println!("{{x}}");}}')
        build_times = {}
        build_times['mzx'], _ = invoke([a.binary, 'build', p / 'main.mz', '-o', p / 'main.mzx'])
        build_times['c'], _ = invoke([a.cc, '-std=c11', '-O3', '-ffp-contract=off', p / 'main.c', '-o', p / 'c'])
        build_times['rust'], _ = invoke([a.rustc, '--edition=2021', '-C', 'opt-level=3', p / 'main.rs', '-o', p / 'rust'])
        commands = {'mzx': [a.binary, 'run', p / 'main.mzx'], 'c': [p / 'c'], 'rust': [p / 'rust']}
        for cmd in commands.values():
            invoke(cmd, expected)
        samples = {k: [] for k in commands}
        rng = random.Random(311)
        for _ in range(a.samples):
            order = list(commands)
            rng.shuffle(order)
            for key in order:
                seconds, _ = invoke(commands[key], expected)
                samples[key].append(seconds)
        _, raw = invoke([a.runner, a.iterations])
        in_process = json.loads(raw)
        in_process['warm_median_s'] = statistics.median(in_process['warm_samples_s'])
        report = {'status': 'experimental baseline, not release performance parity',
                  'platform': platform.platform(), 'cpu': platform.processor(),
                  'machine': platform.machine(), 'iterations': a.iterations,
                  'cpu_model': platform.processor() or next((line.split(':', 1)[1].strip() for line in Path('/proc/cpuinfo').read_text().splitlines() if line.startswith('model name')), 'unknown'),
                  'cc_flags': ['-std=c11', '-O3', '-ffp-contract=off'],
                  'rust_flags': ['--edition=2021', '-C', 'opt-level=3'],
                  'binary_sha256': hashlib.sha256(a.binary.read_bytes()).hexdigest(),
                  'rustc': invoke([a.rustc, '--version'])[1].decode().strip(),
                  'cc': invoke([a.cc, '--version'])[1].decode().splitlines()[0],
                  'method': f'1 warmup + {a.samples} randomized CLI samples/engine; compile excluded; CLI includes startup/loading/JIT/output; one first + 5 warm in-process runs separately',
                  'expected': expected.decode().strip(), 'verified_cli_runs': 3*(a.samples+1),
                  'cli_p95_s': {k: sorted(v)[math.ceil(0.95*len(v))-1] if len(v)>=20 else None for k,v in samples.items()},
                  'p95_note': 'nearest rank, only for >=20 samples; warm has only 5 samples',
                  'compile_s': build_times, 'cli_samples_s': samples,
                  'cli_medians_s': {k: statistics.median(v) for k, v in samples.items()},
                  'in_process': in_process, 'binary_bytes': a.binary.stat().st_size,
                  'codegen': 'O0 MIR; x64 guarded integer add/sub/mul/comparisons, checked helper slow paths; ARM helper baseline'}
        a.output.parent.mkdir(parents=True, exist_ok=True)
        a.output.write_text(json.dumps(report, indent=2) + '\n')
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
