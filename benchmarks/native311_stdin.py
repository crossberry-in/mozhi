#!/usr/bin/env python3
"""Startup-inclusive native stdin smoke benchmark, not a JSON/fs/shell benchmark.
Python only drives native subprocesses. No publication or runtime fallback.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import platform
import statistics
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def measure(binary, args, source, cwd, warmups, samples):
    values = []
    for i in range(warmups + samples):
        start = time.perf_counter_ns()
        result = subprocess.run([str(binary), *args], input=source, cwd=cwd,
                                env={'PATH': ''}, capture_output=True, timeout=10)
        elapsed = (time.perf_counter_ns() - start) / 1_000_000
        if result.returncode != 0 or result.stdout != b'42\n':
            raise RuntimeError('native benchmark output/exit verification failed')
        if i >= warmups:
            values.append(elapsed)
    return {'median_ms': statistics.median(values),
            'min_ms': min(values), 'p95_ms': sorted(values)[math.ceil(.95*len(values))-1],
            'samples_ms': values}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, default=ROOT/'target/release/mz')
    parser.add_argument('--output', type=Path, default=ROOT/'target/native311-stdin-benchmark.json')
    parser.add_argument('--warmups', type=int, default=3)
    parser.add_argument('--samples', type=int, default=15)
    args = parser.parse_args()
    if not 1 <= args.samples <= 1000 or not 0 <= args.warmups <= 100:
        parser.error('samples must be 1..1000; warmups must be 0..100')
    binary = args.binary.resolve()
    small = b'echo(42)\n'
    large = small + b' ' * ((1 << 20) - len(small))
    result = {'architecture': platform.machine(), 'system': platform.system(),
              'binary_sha256': hashlib.sha256(binary.read_bytes()).hexdigest(),
              'version': subprocess.check_output([str(binary), '--version']).decode().strip(),
              'warmups': args.warmups, 'samples': args.samples,
              'scope': 'Startup + input + compile + native JIT + output; 1 MiB case is whitespace-padded source, not file/JSON processing throughput.',
              'cases': {}}
    with tempfile.TemporaryDirectory(prefix='mozhi-stdin-benchmark-') as temp:
        Path(temp, 'small.mz').write_bytes(small)
        cases = [('file_small', ['run', 'small.mz'], b'', len(small)),
                 ('stdin_small', ['-'], small, len(small)),
                 ('stdin_1mib', ['-'], large, len(large))]
        for name, command, source, size in cases:
            result['cases'][name] = {'source_bytes': size,
                **measure(binary, command, source, temp, args.warmups, args.samples)}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    for name, case in result['cases'].items():
        print(f"{name}: median={case['median_ms']:.3f} ms, p95={case['p95_ms']:.3f} ms")
    print(f'Evidence: {args.output}')


if __name__ == '__main__':
    main()
