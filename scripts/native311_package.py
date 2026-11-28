#!/usr/bin/env python3
"""Stage an EXPERIMENTAL native npm package; optionally build a Node-free .deb.
Never publishes/downloads or invents missing target binaries. See docs/NATIVE_311.md.
"""
import argparse
import hashlib
import json
import os
import platform
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[1]
TARGETS = {
    'x86_64-unknown-linux-gnu': ('x64', 62, 'amd64'),
    'aarch64-unknown-linux-gnu': ('arm64', 183, 'arm64'),
}
VERSION = '3.11.0'


def inspect(binary, target):
    data = binary.read_bytes()
    if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('expected little-endian ELF64 executable')
    if struct.unpack_from('<H', data, 18)[0] != TARGETS[target][1]:
        raise ValueError('binary architecture does not match requested target')
    if struct.unpack_from('<H', data, 16)[0] not in (2, 3):
        raise ValueError('ELF is not an executable/PIE')
    dynamic = subprocess.check_output(['readelf', '-dW', str(binary)], text=True)
    libs = re.findall(r'Shared library: \[([^]]+)\]', dynamic)
    allowed = {'libc.so.6', 'libgcc_s.so.1', 'libm.so.6', 'libpthread.so.0',
               'libdl.so.2', 'librt.so.1', 'ld-linux-x86-64.so.2', 'ld-linux-aarch64.so.1'}
    if not libs or set(libs) - allowed or 'libc.so.6' not in libs:
        raise ValueError('unsupported dependency closure; expected GNU libc binary')
    versions = subprocess.check_output(['readelf', '--version-info', str(binary)], text=True)
    glibc = max((tuple(map(int, x.split('.'))) for x in re.findall(r'GLIBC_(\d+(?:\.\d+)+)', versions)), default=None)
    if glibc is None:
        raise ValueError('cannot determine GNU libc requirement')
    return libs, '.'.join(map(str, glibc))


def stage(binary, target, output, make_deb=False, primary=False):
    if target not in TARGETS:
        raise ValueError('unsupported/unvalidated target tuple')
    binary, output = Path(binary).resolve(), Path(output).absolute()
    if output.exists():
        raise ValueError('output must not exist (refusing overwrite)')
    libs, glibc = inspect(binary, target)
    expected_arch = {'x86_64-unknown-linux-gnu': 'x86_64', 'aarch64-unknown-linux-gnu': 'aarch64'}[target]
    if platform.system() != 'Linux' or platform.machine() != expected_arch:
        raise ValueError('stage only on the target native runner after runtime testing')
    smoke = subprocess.run([str(binary), '--version'], capture_output=True,
                           timeout=10, env={'PATH': ''})
    if smoke.returncode or smoke.stdout != f'Mozhi {VERSION} (experimental native)\n'.encode():
        raise ValueError('binary version/product does not match native development package')
    template = json.loads((ROOT / 'npm/native-package.json').read_text())
    if template['version'] != VERSION or template['private'] is not True:
        raise ValueError('native candidate version/release guard mismatch')
    cpu, _, deb_arch = TARGETS[target]
    output.parent.mkdir(parents=True, exist_ok=True)
    # Stage beside destination, then atomically rename only a complete package.
    with tempfile.TemporaryDirectory(prefix='.mozhi-package-', dir=output.parent) as tmp:
        package = Path(tmp) / 'package'
        (package / 'bin').mkdir(parents=True)
        shutil.copyfile(binary, package / 'bin/mz')
        (package / 'bin/mz').chmod(0o755)
        shutil.copyfile(ROOT / 'LICENSE', package / 'LICENSE')
        for p in (ROOT / 'npm/native-notices').glob('RUST-*'):
            shutil.copyfile(p, package / p.name)
        metadata = {**template,
            'name': template['name'] if primary else f'@crossberryweb/mozhi-linux-{cpu}-gnu',
            'os': ['linux'], 'cpu': [cpu], 'libc': ['glibc'],
        }
        shutil.copytree(ROOT / 'docs/native311', package / 'docs')
        (package / 'package.json').write_text(json.dumps(metadata, indent=2) + '\n')
        (package / 'README.md').write_text(
            f'# Experimental native Mozhi {VERSION}\n\n'
            f'Target: `{target}`. GNU libc >= {glibc}. Native `mz`/`mozhi` bins.\n'
            'npm/Node is needed only to install with npm, not to run the binary.\n'
            'No lifecycle scripts or downloaders. Install this target package directly;\n'
            'there is no untested meta-package bin-forwarding assumption.\n\n'
            'Scalar numbers/booleans/string literals, functions, if/else-if/while/for, MIR-only MZX,\n'
            'lazy JIT, verify/inspect and embedded standalone are experimental.\n'
            'Collections, closures, modules/packages/apps, GC, AOT and full-language\n'
            'compatibility are NOT implemented in this development toolchain.\n'
            'Do not replace a working 3.10 installation without assessing these limits.\n'
            'Code runs natively, NOT in an OS security sandbox. No security certification.\n'
            'Offline manual: `mz help` or the bundled docs/index.md.\n'
            'This candidate is private:true: release gates are not complete.\n')
        lock = tomllib.loads((ROOT / 'Cargo.lock').read_text())
        wanted = {'mozhi', 'mozhi-mir', 'mozhi-mzx', 'mozhi-frontend', 'mozhi-engine', 'mozhi-backend-native', 'mozhi-optimizer'}
        components = [dict(type='library', name=p['name'], version=p['version'],
                           licenses=[{'license': {'id': 'MIT'}}])
                      for p in lock['package'] if p['name'] in wanted]
        # Explicitly incomplete for system/Rust transitive components: never mark
        # this source-component inventory a completed release SBOM/audit.
        sbom = {'bomFormat': 'CycloneDX', 'specVersion': '1.5', 'version': 1,
                'metadata': {'properties': [
                    {'name': 'mozhi:status', 'value': 'experimental; OS/Rust transitive audit pending'},
                    {'name': 'mozhi:needed-libraries', 'value': ','.join(libs)},
                    {'name': 'mozhi:minimum-glibc', 'value': glibc}]},
                'components': components,
                'compositions': [{'aggregate': 'incomplete'}]}
        (package / 'sbom.cdx.json').write_text(json.dumps(sbom, indent=2) + '\n')
        digest = hashlib.sha256((package / 'bin/mz').read_bytes()).hexdigest()
        (package / 'checksums-sha256.txt').write_text(f'{digest}  bin/mz\n')
        if make_deb:
            deb = Path(tmp) / 'deb'
            (deb / 'DEBIAN').mkdir(parents=True)
            (deb / 'usr/bin').mkdir(parents=True)
            shutil.copyfile(binary, deb / 'usr/bin/mz')
            (deb / 'usr/bin/mz').chmod(0o755)
            (deb / 'usr/bin/mozhi').symlink_to('mz')
            doc = deb / 'usr/share/doc/mozhi-native-dev'
            doc.mkdir(parents=True)
            for f in package.iterdir():
                if f.is_file() and f.name not in ('package.json', 'checksums-sha256.txt'):
                    shutil.copyfile(f, doc / f.name)
            shutil.copytree(package / 'docs', doc / 'docs')
            depends = f'libc6 (>= {glibc})' + (', libgcc-s1' if 'libgcc_s.so.1' in libs else '')
            (deb / 'DEBIAN/control').write_text(
                f'Package: mozhi-native-dev\nVersion: {VERSION}\nArchitecture: {deb_arch}\n'
                f'Maintainer: Mozhi contributors\nDepends: {depends}\n'
                'Section: devel\nPriority: optional\n'
                'Description: Experimental Mozhi scalar native toolchain, not full 3.11\n')
            for p in deb.rglob('*'):
                if not p.is_symlink():
                    p.chmod(0o755 if p.is_dir() or p == deb / 'usr/bin/mz' else 0o644)
            env = {**os.environ, 'SOURCE_DATE_EPOCH': '0'}
            subprocess.run(['dpkg-deb', '--root-owner-group', '--build', str(deb),
                            str(package / f'mozhi-native-dev_{deb_arch}.deb')], check=True, env=env)
        for p in package.rglob('*'):
            if p.is_file() and p != package / 'bin/mz':
                p.chmod(0o644)
        package.rename(output)
    return output


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--binary', type=Path, required=True)
    ap.add_argument('--target', choices=TARGETS, required=True)
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--deb', action='store_true')
    ap.add_argument('--primary', action='store_true', help='stage main-name native candidate, restricted to this tested tuple; not publishable')
    a = ap.parse_args()
    try:
        print(stage(a.binary, a.target, a.output, a.deb, a.primary))
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        ap.exit(1, f'package staging failed: {e}\n')


if __name__ == '__main__':
    main()
