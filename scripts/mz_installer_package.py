#!/usr/bin/env python3
"""Build bounded Mozhi payloads and installer transport archives. Never publishes.
Runtime layout is Mozhi schema 1, carried as an opaque NXC artifact. Installer
transport archives are NOT claimed to implement nxc's unverified bin/PATH contract.
"""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path
import struct
import tarfile

ROOT = Path(__file__).resolve().parents[1]
TARGETS = {'linux-x86_64': 62, 'linux-aarch64': 183}


def elf(path, machine):
    b = Path(path).read_bytes()
    if len(b) < 64 or b[:7] != b'\x7fELF\x02\x01\x01' or struct.unpack_from('<H', b, 18)[0] != machine:
        raise ValueError('wrong executable architecture')
    if struct.unpack_from('<H', b, 16)[0] not in (2, 3):
        raise ValueError('expected executable or PIE')
    return b


def archive(path, files):
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode='w', format=tarfile.USTAR_FORMAT) as t:
        for name, b in sorted(files.items()):
            h = tarfile.TarInfo(name)
            h.size = len(b)
            h.mode = 0o755 if '/bin/' in name else 0o644
            h.mtime = 0
            t.addfile(h, io.BytesIO(b))
    b = gzip.compress(raw.getvalue(), compresslevel=9, mtime=0)
    if len(b) > 4*1024*1024:
        raise ValueError('artifact exceeds documented NXC 4 MiB limit')
    with Path(path).open('xb') as f:
        f.write(b)
    return {'filename': Path(path).name, 'size': len(b), 'sha256': hashlib.sha256(b).hexdigest()}


def stage(output, runtimes, installers):
    out = Path(output)
    out.mkdir(parents=True, exist_ok=False)
    files = {f'{target}/bin/mz': elf(p, TARGETS[target]) for target, p in runtimes.items()}
    if set(runtimes) != set(TARGETS):
        raise ValueError('both runtime architectures required')
    files['common/LICENSE'] = (ROOT/'LICENSE').read_bytes()
    for path in sorted((ROOT/'docs/native311').glob('*.md')):
        files['common/docs/'+path.name] = path.read_bytes()
    for path in sorted((ROOT/'npm/native-notices').glob('RUST-*')):
        files['common/'+path.name] = path.read_bytes()
    manifest = {'schema': 1, 'package': 'admin/mozhi', 'version': '3.11.0',
        'files': [{'path': p, 'size': len(b), 'sha256': hashlib.sha256(b).hexdigest()} for p,b in sorted(files.items())]}
    payload = {'mozhi/'+p: b for p,b in files.items()}
    payload['mozhi/manifest.json'] = json.dumps(manifest, sort_keys=True).encode()
    runtime = archive(out/'mozhi-3.11.0.tar.gz', payload)
    reports = []
    for target, p in installers.items():
        b = elf(p, TARGETS[target])
        item = archive(out/f'mz-installer-0.1.0-{target}.tar.gz', {
            'mz-installer/bin/mz-installer': b,
            'mz-installer/LICENSE': (ROOT/'LICENSE').read_bytes(),
            'mz-installer/README.md': (ROOT/'installer/README.md').read_bytes()})
        reports.append(dict(item, target=target, status='transport only; NXC executable exposure unverified'))
    report = {'mozhi_version': '3.11.0', 'installer_version': '0.1.0', 'runtime': runtime,
        'installer_transports': reports, 'published': False,
        'blocker': 'No verified NXC native-bin/PATH package contract; do not publish installer transports as working nxc packages.'}
    (out/'staging.json').write_text(json.dumps(report, indent=2)+'\n')
    (out/'checksums-sha256.txt').write_text(''.join(f"{i['sha256']}  {i['filename']}\n" for i in [runtime, *reports]))
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runtime-x64', required=True, type=Path)
    p.add_argument('--runtime-arm64', required=True, type=Path)
    p.add_argument('--installer-x64', required=True, type=Path)
    p.add_argument('--installer-arm64', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    a = p.parse_args()
    print(json.dumps(stage(a.output, {'linux-x86_64': a.runtime_x64, 'linux-aarch64': a.runtime_arm64},
        {'linux-x86_64': a.installer_x64, 'linux-aarch64': a.installer_arm64}), indent=2))


if __name__ == '__main__':
    main()
