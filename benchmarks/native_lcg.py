#!/usr/bin/env python3
"""Verified 500M-step native LCG benchmark, with a captured pre-change emitter.

No published package is changed. Generated C and small reports are retained;
binaries live only in a temporary directory. Requires cc and rustc on PATH
(or --cc / --rustc). Every timed invocation's output is checked.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import random
import shutil
import statistics
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent


def oracle(iterations):
    """Independent O(log N) affine composition, never used as a timed engine."""
    a, c, mul, add, modulus = 1664525, 1013904223, 1, 0, 1 << 32
    n = iterations
    while n:
        if n & 1:
            mul, add = a * mul % modulus, (a * add + c) % modulus
        a, c = a * a % modulus, (a * c + c) % modulus
        n >>= 1
    return (mul * 123456789 + add) % modulus


def invoke(command, expected=None, timeout=120):
    start = time.perf_counter()
    r = subprocess.run(list(map(str, command)), capture_output=True, text=True, timeout=timeout)
    elapsed = time.perf_counter() - start
    if r.returncode:
        raise RuntimeError(f'command failed ({r.returncode}): {command}\n{r.stderr}')
    if expected is not None and r.stdout != expected:
        raise RuntimeError(f'output mismatch: {command}: {r.stdout!r} != {expected!r}')
    return elapsed, r.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rustc', default=shutil.which('rustc'))
    ap.add_argument('--cc', default=os.environ.get('CC', 'cc'))
    ap.add_argument('--iterations', type=int, default=500_000_000)
    ap.add_argument('--warmups', type=int, default=1)
    ap.add_argument('--repetitions', type=int, default=5)
    ap.add_argument('--timeout', type=float, default=120)
    ap.add_argument('--output', type=Path, default=ROOT / 'benchmarks/results/native-lcg-500m')
    args = ap.parse_args()
    if not args.rustc or not 0 <= args.iterations < 2**31 or args.repetitions < 3 or args.warmups < 1:
        ap.error('requires rustc, 0 <= iterations < 2^31, >=3 repetitions and >=1 warmup')
    if args.output.exists():
        ap.error('choose a fresh output directory; never overwrite previous evidence')
    args.output.mkdir(parents=True)
    expected = str(oracle(args.iterations)) + '\n'
    if args.iterations == 500_000_000 and expected != '3673082389\n':
        raise RuntimeError('independent oracle does not match the requested expected value')
    source = f'''n = {args.iterations}
x = 123456789
i = 0
while i < n {{
    x = (x * 1664525 + 1013904223) % 4294967296
    i = i + 1
}}
echo(x)
'''
    cc_flags = ['-std=c11', '-O3', '-ffp-contract=off']
    rust_flags = ['--edition=2021', '-C', 'opt-level=3']
    reference_c = f'''#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
int main(void) {{
    uint32_t x = UINT32_C(123456789);
    for (uint64_t i = 0; i < UINT64_C({args.iterations}); ++i)
        x = x * UINT32_C(1664525) + UINT32_C(1013904223);
    printf("%" PRIu32 "\\n", x);
    return 0;
}}
'''
    reference_rust = f'''fn main() {{
    let mut x = 123456789u32;
    for _ in 0..{args.iterations}u64 {{
        x = x.wrapping_mul(1664525).wrapping_add(1013904223);
    }}
    println!("{{}}", x);
}}
'''
    cpu = platform.processor()
    if Path('/proc/cpuinfo').exists():
        cpu = next((s.split(':', 1)[1].strip() for s in Path('/proc/cpuinfo').read_text().splitlines()
                    if s.startswith('model name')), cpu)
    data = {'iterations': args.iterations, 'expected': expected.strip(),
            'warmups': args.warmups, 'repetitions': args.repetitions,
            'architecture': platform.machine(), 'cpu': cpu, 'platform': platform.platform(),
            'timing': 'wall-clock process time; startup/printing included; compilation excluded',
            'cc': invoke([args.cc, '--version'])[1].splitlines()[0],
            'rustc': invoke([args.rustc, '--version'])[1].strip(),
            'c_flags': cc_flags, 'rust_flags': rust_flags,
            'host_specific_flags': False, 'source_sha256': {}, 'engines': {}}
    sources = {'workload.mz': source, 'reference.c': reference_c, 'reference.rs': reference_rust}
    for name, text in sources.items():
        (args.output / name).write_text(text)
    for path in [ROOT / 'mozhi-fast/src/native_build.rs', ROOT / 'mozhi-fast/src/native_build/integer.rs',
                 ROOT / 'benchmarks/native/baseline_native_build.rs', ROOT / 'mozhi-fast/src/parser.rs',
                 ROOT / 'mozhi-fast/src/lexer.rs', ROOT / 'mozhi-fast/src/token.rs', ROOT / 'mozhi-fast/src/ast.rs']:
        data['source_sha256'][str(path.relative_to(ROOT))] = hashlib.sha256(path.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix='mozhi-native-lcg-') as tmp:
        work = Path(tmp)
        # Separate emitter compilation from generated-program compilation/run.
        data['emitter_build_seconds'] = {}
        for variant in ('before', 'after'):
            driver = work / ('emit-' + variant)
            flags = ['--cfg', 'mozhi_baseline'] if variant == 'before' else []
            seconds, _ = invoke([args.rustc, '--edition=2021', '-O', *flags,
                                  ROOT / 'benchmarks/native/emit.rs', '-o', driver])
            data['emitter_build_seconds'][variant] = seconds
            invoke([driver, args.output / 'workload.mz', args.output / (variant + '.c')])
        binaries = {}
        for engine, file in [('before', 'before.c'), ('after', 'after.c'), ('c', 'reference.c'), ('rust', 'reference.rs')]:
            binary = work / engine
            compiler, flags = (args.rustc, rust_flags) if engine == 'rust' else (args.cc, cc_flags)
            seconds, _ = invoke([compiler, *flags, args.output / file, *([] if engine == 'rust' else ['-lm']), '-o', binary])
            binaries[engine] = binary
            data['engines'][engine] = {'compile_seconds': seconds, 'binary_bytes': binary.stat().st_size,
                                       'binary_sha256': hashlib.sha256(binary.read_bytes()).hexdigest(),
                                       'samples_seconds': []}
        rng = random.Random(731)
        for round_ in range(args.warmups + args.repetitions):
            order = list(binaries); rng.shuffle(order)
            for engine in order:
                seconds, _ = invoke([binaries[engine]], expected, args.timeout)
                measured = round_ >= args.warmups
                print(f'{engine}: {seconds:.6f}s ({"sample" if measured else "warmup"}); output verified', flush=True)
                if measured:
                    data['engines'][engine]['samples_seconds'].append(seconds)
            # Keep incremental evidence if a later invocation fails/times out.
            (args.output / 'samples.json').write_text(json.dumps(data, indent=2) + '\n')
        baseline = statistics.median(data['engines']['before']['samples_seconds'])
        for value in data['engines'].values():
            value['median_seconds'] = statistics.median(value['samples_seconds'])
            value['speedup_vs_before'] = baseline / value['median_seconds']
        data['complete'] = True
    (args.output / 'report.json').write_text(json.dumps(data, indent=2) + '\n')
    lines = ['# Verified native LCG benchmark', '', f'Iterations: {args.iterations:,}; output: `{expected.strip()}`.',
             f'{args.warmups} warmup(s), {args.repetitions} measured runs; medians, compilation excluded.', '',
             f'CPU: {cpu}; architecture: {data["architecture"]}.', '',
             '| Engine | Median seconds | Speedup vs before | Binary bytes | Compile seconds |',
             '|---|---:|---:|---:|---:|']
    for name, v in data['engines'].items():
        lines.append(f'| {name} | {v["median_seconds"]:.6f} | {v["speedup_vs_before"]:.2f}x | {v["binary_bytes"]} | {v["compile_seconds"]:.6f} |')
    lines.extend(['', f'C: `{args.cc} {" ".join(cc_flags)} ... -lm`; Rust: `{args.rustc} {" ".join(rust_flags)}`.',
                  '', 'All warmups and measured outputs were verified. No host-specific tuning, cached answers or estimated timings.',
                  'Before/after C, source fingerprints and all raw samples accompany this report.',
                  'One scalar benchmark is not evidence of full-language parity or universal speed.'])
    (args.output / 'report.md').write_text('\n'.join(lines) + '\n')
    print('\n'.join(lines))


if __name__ == '__main__':
    main()
