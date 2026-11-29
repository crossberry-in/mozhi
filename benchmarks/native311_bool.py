#!/usr/bin/env python3
"""Paired native Bool-truthiness benchmark. Times retained Engine::run, not startup.
Requires separately built before/after native311_integer_bench workers. No build,
network, publication, cached answers or startup-time subtraction in this driver.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import platform
import random
import statistics

from native311_arm64 import Worker, WORKLOADS, expected


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', type=Path, required=True)
    parser.add_argument('--after', type=Path, required=True)
    parser.add_argument('--iterations', type=int, default=2_000_000)
    parser.add_argument('--warmups', type=int, default=3)
    parser.add_argument('--samples', type=int, default=21)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if platform.system() != 'Linux' or platform.machine() not in ('x86_64', 'aarch64'):
        parser.error('requires native Linux x64 or ARM64; do not use emulation timings')
    if not 1 <= args.iterations <= 10_000_000 or not 1 <= args.warmups <= 100 or not 7 <= args.samples <= 1000:
        parser.error('requires 1..10M iterations, 1..100 warmups, 7..1000 samples')
    if args.output.exists():
        parser.error('refusing to overwrite benchmark evidence')
    paths = {key: getattr(args, key).resolve() for key in ('before', 'after')}
    report = {'version': '3.11.0', 'machine': platform.machine(),
              'method': 'O0, retained native Engine, randomized paired order; every output and block count checked; setup/first-JIT excluded from warm samples',
              'unit': 'ns per full source loop iteration, NOT per primitive operation or process startup',
              'iterations': args.iterations, 'warmups': args.warmups,
              'samples': args.samples, 'seed': 311,
              'worker_sha256': {key: hashlib.sha256(path.read_bytes()).hexdigest() for key, path in paths.items()},
              'cases': []}
    rng = random.Random(311)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    for workload in WORKLOADS:
        workers = {}
        try:
            order = list(paths)
            rng.shuffle(order)
            for key in order:
                workers[key] = Worker(paths[key], workload, args.iterations, 120)
            wanted = expected(workload, args.iterations)
            blocks = args.iterations * (4 if workload == 'compare' else 2) + 3
            sources = set()
            engines = {}
            for key, worker in workers.items():
                meta = worker.meta
                if meta['version'] != '3.11.0' or meta['machine'] != platform.machine() or meta['expected'] != wanted or meta['blocks'] != blocks:
                    raise RuntimeError('worker identity/output/fuel mismatch')
                sources.add(meta['source'])
                engines[key] = {**meta, 'samples_ns_per_iteration': []}
            if len(sources) != 1:
                raise RuntimeError('before/after source differs')
            for round_ in range(args.warmups + args.samples):
                order = list(workers)
                rng.shuffle(order)
                for key in order:
                    result = workers[key].run()
                    if result['output'] != wanted or result['blocks'] != blocks or not math.isfinite(result['seconds']) or result['seconds'] <= 0:
                        raise RuntimeError('timed output/fuel/time validation failed')
                    if round_ >= args.warmups:
                        engines[key]['samples_ns_per_iteration'].append(result['seconds'] * 1e9 / args.iterations)
            for engine in engines.values():
                values = engine['samples_ns_per_iteration']
                engine['median_ns_per_iteration'] = statistics.median(values)
                engine['min_ns_per_iteration'] = min(values)
                engine['p95_ns_per_iteration'] = sorted(values)[math.ceil(.95*len(values))-1]
            ratio = engines['before']['median_ns_per_iteration'] / engines['after']['median_ns_per_iteration']
            report['cases'].append({'workload': workload, 'engines': engines, 'before_over_after': ratio})
            args.output.write_text(json.dumps(report, indent=2)+'\n')
            print(f"{workload}: {engines['before']['median_ns_per_iteration']:.2f} -> {engines['after']['median_ns_per_iteration']:.2f} ns/iteration; {ratio:.3f}x", flush=True)
        finally:
            for worker in workers.values():
                worker.close()
    report['complete'] = True
    args.output.write_text(json.dumps(report, indent=2)+'\n')


if __name__ == '__main__':
    main()
