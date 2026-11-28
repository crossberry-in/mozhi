#!/usr/bin/env python3
"""Verified process-wall-clock comparisons. No synthetic or hardcoded timings."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import random
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
WORKLOADS = ('startup', 'loops', 'arithmetic', 'calls', 'recursion', 'arrays',
             'objects', 'strings', 'fibonacci', 'primes', 'allocation', 'fileio')
SIZES = (1_000_000, 10_000_000, 50_000_000, 100_000_000)


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def source_digest():
    hasher = hashlib.sha256()
    for base in ('interpreter/src', 'interpreter/include', 'mozhi-fast/src'):
        for path in sorted((ROOT / base).rglob('*')):
            if path.is_file():
                hasher.update(str(path.relative_to(ROOT)).encode())
                hasher.update(path.read_bytes())
    return hasher.hexdigest()


def invoke(command, cwd, timeout):
    start = time.perf_counter_ns()
    try:
        result = subprocess.run(command, cwd=cwd, env=dict(os.environ, MOZHI_NO_AI='1'),
                                capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return {'status': 'timeout', 'timeout_s': timeout}
    elapsed = (time.perf_counter_ns() - start) / 1_000_000_000
    if result.returncode:
        return {'status': 'error', 'returncode': result.returncode,
                'stderr': result.stderr.decode(errors='replace')[-4000:]}
    return {'status': 'ok', 'seconds': elapsed,
            'output': result.stdout.decode(errors='strict').strip()}


def measure_case(commands, cwd, args, seed):
    # Independent language references, not expected constants or optimizer output.
    states = {name: {'status': 'pending', 'samples_s': []} for name in commands}
    rust = invoke(commands['rust'], cwd, args.timeout)
    if rust['status'] == 'timeout':
        for name, state in states.items():
            state.update(status='not-run-reference-timeout', verified_against_rust=False,
                         verified_against_python=False)
        states['rust'].update(rust)
        return {'expected_output': None, 'python_reference_status': 'not-run-reference-timeout',
                'three_language_reference_verified': False, 'engines': states,
                'before_over_after_speedup': {}}
    if rust['status'] != 'ok':
        raise RuntimeError('Rust reference failed: ' + repr(rust))
    expected = rust['output']
    reference = invoke(commands['python'], cwd, args.timeout)
    reference_ok = reference['status'] == 'ok' and reference['output'] == expected
    if reference['status'] == 'ok' and not reference_ok:
        raise RuntimeError('Rust and Python disagree: ' + repr((expected, reference['output'])))
    randomizer = random.Random(seed)
    # Verification is done on every warmup and timed invocation, not only once.
    for round_index in range(args.warmups + args.repetitions):
        names = list(commands)
        randomizer.shuffle(names)
        for name in names:
            state = states[name]
            if state['status'] not in ('pending', 'ok'):
                continue
            if name == 'python' and reference['status'] != 'ok':
                state.update(reference)
                continue
            result = invoke(commands[name], cwd, args.timeout)
            if result['status'] != 'ok':
                state.update(result)
                continue
            if result['output'] != expected:
                state.update(status='mismatch', expected=expected, actual=result['output'])
                continue
            state['status'] = 'ok'
            if round_index >= args.warmups:
                state['samples_s'].append(result['seconds'])
    for state in states.values():
        state['verified_against_rust'] = state['status'] == 'ok'
        state['verified_against_python'] = state['status'] == 'ok' and reference_ok
        if state['status'] == 'ok' and len(state['samples_s']) == args.repetitions:
            state['median_s'] = statistics.median(state['samples_s'])
            state['min_s'] = min(state['samples_s'])
            state['max_s'] = max(state['samples_s'])
    rust_median = states['rust'].get('median_s')
    python_median = states['python'].get('median_s')
    for state in states.values():
        median = state.get('median_s')
        if median is not None and reference_ok:
            if rust_median:
                state['time_over_rust'] = median / rust_median
            if python_median:
                state['time_over_python'] = median / python_median
    speedups = {}
    for kind in ('c', 'vm'):
        before = states.get(kind + '-before', {}).get('median_s')
        after = states.get(kind + '-after', {}).get('median_s')
        if before and after and reference_ok:
            speedups[kind] = before / after
    return {'expected_output': expected, 'python_reference_status': reference['status'],
            'three_language_reference_verified': reference_ok,
            'engines': states, 'before_over_after_speedup': speedups}


def markdown(report):
    lines = ['# Mozhi runtime measurements', '',
             'Measured process wall time, including startup/loading/output. Lower is better.',
             'C timings also include lexing/parsing; VM timings load precompiled bytecode.',
             'Compilation is separate. No startup subtraction or Rust-equivalence claims.', '',
             f"Platform: `{report['metadata']['platform']}`", '',
             '| Workload | N | Engine | Median ms | / Rust | / Python | Status |',
             '| --- | ---: | --- | ---: | ---: | ---: | --- |']
    for case in report['cases']:
        for engine, state in case['engines'].items():
            def fmt(key, scale=1):
                value = state.get(key)
                return f'{value * scale:.4f}' if value is not None else '—'
            lines.append(f"| {case['workload']} | {case['n']} | {engine} | {fmt('median_s', 1000)} | {fmt('time_over_rust')} | {fmt('time_over_python')} | {state['status']} |")
    lines += ['', '## Before / after speedup', '',
              '| Workload | N | C | VM |', '| --- | ---: | ---: | ---: |']
    for case in report['cases']:
        speedups = case['before_over_after_speedup']
        c = f"{speedups['c']:.3f}×" if 'c' in speedups else '—'
        vm = f"{speedups['vm']:.3f}×" if 'vm' in speedups else '—'
        lines.append(f"| {case['workload']} | {case['n']} | {c} | {vm} |")
    lines += ['', 'A speedup below 1 is a regression. Missing ratios are not successes.',
              'Timeouts/error/mismatch rows are retained; medians require all timed samples.',
              'Ratios require agreement between the independent Rust and Python references.', '',
              '## Compilation seconds', '', '```json',
              json.dumps(report['compilation'], indent=2), '```', '',
              '## Methodology / limitations', '', *['- ' + text for text in report['notes']], '']
    return '\n'.join(lines)


def save(report, prefix):
    prefix.with_suffix('.json').write_text(json.dumps(report, indent=2) + '\n')
    prefix.with_suffix('.md').write_text(markdown(report))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for kind in ('c-before', 'c-after', 'vm-before', 'vm-after'):
        parser.add_argument('--' + kind, type=Path)
    parser.add_argument('--rustc', default=shutil.which('rustc'))
    parser.add_argument('--python', default=sys.executable)
    parser.add_argument('--sizes', type=int, nargs='+', default=list(SIZES))
    parser.add_argument('--workloads', choices=WORKLOADS, nargs='+', default=list(WORKLOADS))
    parser.add_argument('--repetitions', type=int, default=5)
    parser.add_argument('--warmups', type=int, default=2)
    parser.add_argument('--timeout', type=float, default=60)
    parser.add_argument('--seed', type=int, default=20261127)
    parser.add_argument('--output', type=Path, required=True, help='Fresh report prefix without .json/.md')
    args = parser.parse_args()
    if not args.rustc:
        parser.error('install rustc or provide --rustc (optimized native reference is mandatory)')
    if args.repetitions < 2 or args.warmups < 1 or args.timeout <= 0 or any(n < 0 or n > 100_000_000 for n in args.sizes):
        parser.error('use repetitions >= 2, warmups >= 1, timeout > 0, and 0 <= N <= 100M')
    engines = {kind: getattr(args, kind.replace('-', '_')).resolve()
               for kind in ('c-before', 'c-after', 'vm-before', 'vm-after')
               if getattr(args, kind.replace('-', '_'))}
    if not engines:
        parser.error('provide at least one C or VM binary')
    prefix = args.output.resolve()
    prefix.parent.mkdir(parents=True, exist_ok=True)
    if prefix.with_suffix('.json').exists() or prefix.with_suffix('.md').exists():
        parser.error('choose a new output prefix; historical reports are never overwritten')
    report = {'metadata': {'clock': 'perf_counter_ns', 'platform': platform.platform(),
                           'machine': platform.machine(), 'python': platform.python_version(),
                           'cpu_count': os.cpu_count(),
                           'recorded_at_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
                           'source_sha256': source_digest(),
                           'rustc': subprocess.check_output([args.rustc, '--version'], text=True).strip(),
                           'binary_sha256': {name: digest(path) for name, path in engines.items()},
                           'template_sha256': digest(HERE / 'mozhi/workloads.mz.in'),
                           'reference_sha256': {lang: digest(HERE / lang / file)
                                                for lang, file in [('rust', 'workloads.rs'), ('python', 'workloads.py')]},
                           'repetitions': args.repetitions, 'warmups': args.warmups,
                           'seed': args.seed, 'timeout_s': args.timeout},
              'compilation': {}, 'cases': [], 'notes': [
                  'Shared virtualized Linux host; not isolated CPU hardware. Raw samples and hashes are retained.',
                  'Each sample is a fresh process. Page caches are warm; file I/O is not a cold-disk benchmark.',
                  'All workloads use the same algorithms, fixed positive operands, and exact decimal stdout checks.',
                  'N means loop iterations except primes (inclusive upper bound); startup always does zero work.',
                  'Rust -O may inline, remove allocations, or simplify loops; no artificial anti-optimization barriers.',
                  'Interpreter and VM are separate implementations with known compatibility gaps; do not conflate them.',
                  'Overflow is excluded from these performance inputs and tested separately; no feature-removing fast mode.',
                  'C parsing is included in execution; Rust and VM code compilation is measured separately.',
                  'Timeouts are real observations, not extrapolations. Increase --timeout to finish larger workloads.']}
    failed = False
    with tempfile.TemporaryDirectory(prefix='mozhi-runtime-bench-') as tmp:
        work = Path(tmp)
        rust = work / ('reference.exe' if os.name == 'nt' else 'reference')
        compilation = invoke([args.rustc, '-O', '--edition=2021', str(HERE / 'rust/workloads.rs'), '-o', str(rust)], work, 120)
        if compilation['status'] != 'ok':
            raise RuntimeError('Rust compilation failed: ' + repr(compilation))
        report['compilation']['rust'] = compilation['seconds']
        for workload in args.workloads:
            for n in ([0] if workload == 'startup' else args.sizes):
                source = (HERE / 'mozhi/workloads.mz.in').read_text().replace('__N__', str(n)).replace('__WORKLOAD__', workload)
                script = work / 'case.mz'
                script.write_text(source)
                commands = {'rust': [str(rust), workload, str(n)],
                            'python': [args.python, str(HERE / 'python/workloads.py'), workload, str(n)]}
                vm_engines = {name: path for name, path in engines.items() if name.startswith('vm-')}
                if vm_engines:
                    compiler = next(iter(vm_engines.values()))
                    compiled = work / 'case.mzb'
                    build = invoke([str(compiler), 'build', str(script), '-o', str(compiled)], work, 30)
                    if build['status'] != 'ok':
                        raise RuntimeError('Bytecode compilation failed: ' + repr(build))
                    report['compilation'][f'vm/{workload}/{n}'] = build['seconds']
                for name, binary in engines.items():
                    commands[name] = ([str(binary), 'run', str(work / 'case.mzb')] if name.startswith('vm-')
                                      else [str(binary), '--no-ai', str(script)])
                case = measure_case(commands, work, args, args.seed + len(report['cases']))
                case.update(workload=workload, n=n, source_sha256=hashlib.sha256(source.encode()).hexdigest())
                report['cases'].append(case)
                failed |= any(state['status'] in ('error', 'mismatch') for state in case['engines'].values())
                save(report, prefix)
                print(workload, n, {name: (round(state['median_s'], 6) if 'median_s' in state else state['status'])
                                   for name, state in case['engines'].items()}, flush=True)
    print('Reports:', prefix.with_suffix('.md'), prefix.with_suffix('.json'))
    return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
