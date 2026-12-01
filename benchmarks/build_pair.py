#!/usr/bin/env python3
"""Build an isolated before/after pair without modifying the working checkout.

Only the two optimized runtime files are taken from --baseline-ref. All other
files come from the same current worktree, to isolate the optimization itself.
Requires a C++17 compiler, SQLite development files, make and rustc; no Cargo crates.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
FILES = ('interpreter/src/object.cpp', 'mozhi-fast/src/vm.rs')


def run(command, cwd, log):
    start = time.perf_counter()
    with log.open('w') as output:
        result = subprocess.run(command, cwd=cwd, stdout=output, stderr=subprocess.STDOUT, timeout=180)
    if result.returncode:
        raise RuntimeError('Build failed; see ' + str(log))
    return time.perf_counter() - start


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline-ref', required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--rustc', default=shutil.which('rustc'))
    parser.add_argument('--cc', default=os.environ.get('CC', 'cc'))
    parser.add_argument('--cxx', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--sqlite-include', type=Path)
    parser.add_argument('--ldlibs', help='Optional explicit make LDLIBS override; normally use Makefile detection')
    args = parser.parse_args()
    if not args.rustc:
        parser.error('provide --rustc or install Rust')
    rustc = str(Path(args.rustc).resolve()) if Path(args.rustc).exists() else args.rustc
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        parser.error('output directory must be empty')
    # Compare only C++ baselines; injecting historical C into a C++ build is not
    # an isolated optimization measurement. Historical results remain unchanged.
    if subprocess.run(['git', 'cat-file', '-e', args.baseline_ref + ':' + FILES[0]],
                      cwd=ROOT, stderr=subprocess.DEVNULL).returncode:
        parser.error('baseline must contain migrated object.cpp; use the historical script with C baselines')
    old = {name: subprocess.check_output(['git', 'show', args.baseline_ref + ':' + name], cwd=ROOT)
           for name in FILES}
    record = {'baseline_ref': args.baseline_ref, 'changed_baseline_files': list(FILES),
              'rustc_flags': ['-O', '--edition=2021'], 'c_flags': '-O2 (Makefile defaults)',
              'build_seconds': {}, 'binary_sha256': {}}
    with tempfile.TemporaryDirectory(prefix='mozhi-perf-build-') as tmp:
        work = Path(tmp)
        for variant in ('before', 'after'):
            stage = work / variant
            for relative in ('interpreter/src', 'interpreter/include', 'interpreter/vendor/sha-rfc6234', 'mozhi-fast/src'):
                shutil.copytree(ROOT / relative, stage / relative)
            shutil.copyfile(ROOT / 'interpreter/Makefile', stage / 'interpreter/Makefile')
            if variant == 'before':
                for name, source in old.items():
                    (stage / name).write_bytes(source)
            destination = output / variant
            destination.mkdir()
            command = ['make', '-C', str(stage / 'interpreter'), '-j2', 'CC=' + args.cc, 'RUSTC=' + rustc, 'CXX=' + args.cxx]
            if args.ldlibs:
                command.append('LDLIBS=' + args.ldlibs)
            if args.sqlite_include:
                command.append('CPPFLAGS=-Iinclude -Ivendor/sha-rfc6234 -I' + str(args.sqlite_include.resolve()))
            record['build_seconds'][variant + '/c'] = run(command, stage, output / (variant + '-c.log'))
            binary = destination / 'mozhi'
            shutil.copyfile(stage / 'interpreter/build/mozhi', binary)
            binary.chmod(0o755)
            fast = destination / 'mozhi-fast'
            record['build_seconds'][variant + '/vm'] = run(
                [rustc, '-O', '--edition=2021', str(stage / 'mozhi-fast/src/main.rs'), '-o', str(fast)],
                stage, output / (variant + '-vm.log'))
            for name, path in [('c', binary), ('vm', fast)]:
                record['binary_sha256'][variant + '/' + name] = hashlib.sha256(path.read_bytes()).hexdigest()
    (output / 'build.json').write_text(json.dumps(record, indent=2) + '\n')
    print(json.dumps(record, indent=2))


if __name__ == '__main__':
    main()
