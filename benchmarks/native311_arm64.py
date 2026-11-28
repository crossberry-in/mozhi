#!/usr/bin/env python3
"""Compare identical before/after Phase-1 benchmark workers on actual ARM64.
No compilation in timings. Workers retain Engine/JIT code; randomize warm runs.
--allow-host-control is ONLY a non-ARM harness/control check, never ARM evidence.
"""
import argparse
import hashlib
import json
import math
import platform
from pathlib import Path
import random
import select
import statistics
import subprocess

WORKLOADS = ('add', 'sub', 'mul', 'compare', 'lcg')
# Derived from O0 source/CFG, not a runtime profiler measurement. Includes binary,
# Truthy and per-block tick calls; excludes once-per-run Print and initialization.
HELPERS = {'add': (6, 3), 'sub': (6, 3), 'mul': (6, 3),
           'compare': (10, 6), 'lcg': (8, 4)}


def lcg(n):
    a, c, mul, add, modulus = 1664525, 1013904223, 1, 0, 1 << 32
    while n:
        if n & 1:
            mul, add = a * mul % modulus, (a * add + c) % modulus
        a, c = a * a % modulus, (a * c + c) % modulus
        n >>= 1
    return (mul * 123456789 + add) % modulus


def expected(workload, n):
    return str({'add': lambda: 7 + 3*n, 'sub': lambda: 7 - 3*n,
                'mul': lambda: 7 if n % 2 == 0 else -7,
                'compare': lambda: n, 'lcg': lambda: lcg(n)}[workload]()) + '\n'


class Worker:
    def __init__(self, path, workload, n, timeout):
        self.timeout = timeout
        self.process = subprocess.Popen([str(path), workload, str(n)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            self.meta = self.read()
        except BaseException:
            self.close()
            raise

    def read(self):
        if not select.select([self.process.stdout], [], [], self.timeout)[0]:
            raise TimeoutError('benchmark worker timed out; not a timing sample')
        line = self.process.stdout.readline()
        if not line:
            raise RuntimeError('worker exited: ' + self.process.stderr.read().decode(errors='replace'))
        return json.loads(line)

    def run(self):
        self.process.stdin.write(b'run\n')
        self.process.stdin.flush()
        return self.read()

    def close(self):
        self.process.stdin.close()
        try:
            code = self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
            raise
        if code:
            raise RuntimeError(f'worker exit {code}: ' + self.process.stderr.read().decode(errors='replace'))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--before', type=Path, required=True)
    ap.add_argument('--after', type=Path, required=True)
    ap.add_argument('--iterations', type=int, default=10_000_000)
    ap.add_argument('--warmups', type=int, default=2)
    ap.add_argument('--samples', type=int, default=15)
    ap.add_argument('--timeout', type=float, default=120)
    ap.add_argument('--allow-host-control', action='store_true')
    ap.add_argument('--output', type=Path, required=True)
    a = ap.parse_args()
    native_arm = platform.system() == 'Linux' and platform.machine() == 'aarch64'
    if not native_arm and not a.allow_host_control:
        ap.error('requires actual Linux ARM64; emulation/host control is not performance evidence')
    if not 1 <= a.iterations <= 10_000_000 or a.warmups < 1 or a.samples < 5 or a.timeout <= 0:
        ap.error('requires 1..10M iterations, >=1 warmup, >=5 samples, positive timeout')
    if a.output.exists():
        ap.error('output exists; refusing to overwrite evidence')
    paths = {k: getattr(a, k).resolve() for k in ('before', 'after')}
    report = {'version': '3.11.0', 'native_arm64': native_arm,
        'status': 'native ARM64 measurement' if native_arm else 'NON-ARM harness/control ONLY',
        'platform': platform.platform(), 'machine': platform.machine(),
        'cpuinfo': Path('/proc/cpuinfo').read_text() if Path('/proc/cpuinfo').exists() else None,
        'method': 'O0; compilation/setup/first-JIT separate; retained Engine warm runs; output and block fuel verified every run; randomized paired order; no startup subtraction',
        'iterations': a.iterations, 'warmups': a.warmups, 'samples': a.samples,
        'seed': 311, 'binary_sha256': {k: hashlib.sha256(p.read_bytes()).hexdigest() for k,p in paths.items()},
        'helper_count_basis': 'static O0 source/CFG derivation, not measured profile; integer nonoverflow paths only; no Print/initialization',
        'cases': []}
    a.output.parent.mkdir(parents=True, exist_ok=True)
    rng = random.Random(311)
    for workload in WORKLOADS:
        workers = {}
        try:
            # Randomize setup order too, though first-JIT has only one sample.
            order = list(paths); rng.shuffle(order)
            for key in order:
                workers[key] = Worker(paths[key], workload, a.iterations, a.timeout)
            exp = expected(workload, a.iterations)
            case = {'workload': workload, 'expected': exp, 'engines': {}}
            sources = set()
            for key, w in workers.items():
                m = w.meta
                if m['version'] != '3.11.0' or m['machine'] != platform.machine() or m['expected'] != exp:
                    raise RuntimeError(f'worker version/machine/output mismatch: {m}')
                sources.add(m['source'])
                case['engines'][key] = {**m, 'warm_samples_s': [],
                    'helpers_per_iteration_static': HELPERS[workload][0 if key == 'before' else 1] if native_arm else None}
            if len(sources) != 1:
                raise RuntimeError('before/after workloads differ')
            case['source_sha256'] = hashlib.sha256(next(iter(sources)).encode()).hexdigest()
            for round_ in range(a.warmups + a.samples):
                order = list(workers); rng.shuffle(order)
                for key in order:
                    r = workers[key].run()
                    if r['output'] != exp or r['blocks'] != workers[key].meta['blocks'] or not math.isfinite(r['seconds']) or r['seconds'] <= 0:
                        raise RuntimeError(f'invalid result: {key}: {r}')
                    if round_ >= a.warmups:
                        case['engines'][key]['warm_samples_s'].append(r['seconds'])
            for result in case['engines'].values():
                result['warm_median_s'] = statistics.median(result['warm_samples_s'])
                result['warm_min_s'] = min(result['warm_samples_s'])
                result['warm_max_s'] = max(result['warm_samples_s'])
            if native_arm:
                case['before_over_after'] = case['engines']['before']['warm_median_s'] / case['engines']['after']['warm_median_s']
            report['cases'].append(case)
            a.output.write_text(json.dumps(report, indent=2) + '\n')
            print(workload, {k: v['warm_median_s'] for k, v in case['engines'].items()}, flush=True)
        finally:
            for worker in workers.values():
                worker.close()
    report['complete'] = True
    a.output.write_text(json.dumps(report, indent=2) + '\n')
    print('Raw samples, code sizes and metadata:', a.output)


if __name__ == '__main__':
    main()
