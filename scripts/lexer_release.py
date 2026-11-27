#!/usr/bin/env python3
"""Stage only binary lexer release files; optionally publish and test the live install."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import tarfile
import tempfile
import tomllib
import zipfile

from packages import run

ROOT = Path(__file__).resolve().parent.parent
PACKAGE = ROOT / 'pkgs/lexer'
PUBLIC = ('package.toml', 'mozhi.toml', 'README.md', 'src/mod.mz',
          'tests/lexer.test.mz', 'examples/demo.mz')
ARCHITECTURES = {'linux-x64': 62, 'linux-arm64': 183}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_elf(path, machine):
    header = path.read_bytes()[:64]
    if len(header) < 64 or header[:6] != b'\x7fELF\x02\x01':
        raise RuntimeError('Expected a 64-bit little-endian ELF executable: ' + str(path))
    if struct.unpack_from('<H', header, 18)[0] != machine:
        raise RuntimeError('ELF architecture mismatch: ' + str(path))


def check_public_tree(stage):
    allowed = set(PUBLIC) | {'SHA256SUMS'} | {f'bin/{arch}/mozhi-lexer' for arch in ARCHITECTURES}
    actual = set()
    for path in stage.rglob('*'):
        if path.is_symlink():
            raise RuntimeError('No symlinks in binary releases')
        if path.is_file():
            actual.add(path.relative_to(stage).as_posix())
    if actual != allowed:
        raise RuntimeError('Unexpected release content: ' + repr(actual ^ allowed))
    return sorted(allowed)


def verify_metadata(mz, stage, consumer, env):
    source = (stage / 'tests/lexer.test.mz').read_text()
    (consumer / 'smoke.mz').write_text(source.replace('"../src/mod.mz"', '"mozhi-lexer"'))
    run([mz, '--no-ai', 'run', 'smoke.mz'], consumer, env)


def verify_binaries(installed, expected, env):
    for arch, machine in ARCHITECTURES.items():
        binary = installed / f'bin/{arch}/mozhi-lexer'
        check_elf(binary, machine)
        if sha(binary) != expected[arch]:
            raise RuntimeError('Installed binary digest mismatch: ' + arch)
        testing = dict(env, MOZHI_LEXER_BIN=str(binary))
        if arch == 'linux-arm64':
            testing['LEXER_RUNNER'] = 'qemu-aarch64 -L /usr/aarch64-linux-gnu'
        else:
            testing.pop('LEXER_RUNNER', None)
        run(['python3', ROOT / 'tests/lexer_binary_test.py'], installed, testing)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--x64', type=Path, required=True)
    parser.add_argument('--arm64', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--publish', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    report_path = output / 'lexer-release.json'
    if report_path.exists():
        raise RuntimeError('Use a fresh output directory')
    mz, nxc = shutil.which('mz'), shutil.which('nxc')
    if not mz or not shutil.which('qemu-aarch64'):
        raise RuntimeError('Install mz and qemu-user before verifying a dual-architecture release')
    if args.publish and (not nxc or not os.environ.get('NXC_TOKEN', '').strip()):
        raise RuntimeError('Publishing requires nxc and the NXC_TOKEN Actions secret')
    report = {'result': 'RUNNING', 'published': False, 'anonymous_install_verified': False}
    try:
        with tempfile.TemporaryDirectory(prefix='mozhi-lexer-release-') as tmp:
            work = Path(tmp)
            stage = work / 'mozhi-lexer'
            for relative in PUBLIC:
                target = stage / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(PACKAGE / relative, target)
            if (stage / 'mozhi.toml').read_bytes() != (stage / 'package.toml').read_bytes():
                raise RuntimeError('Synchronize both package manifests')
            config = tomllib.loads((stage / 'package.toml').read_text())['package']
            native = tomllib.loads((PACKAGE / 'native/Cargo.toml').read_text())['package']
            if native['version'] != config['version'] or config['name'] != 'mozhi-lexer':
                raise RuntimeError('Native and package versions must match')
            report.update(name=config['name'], version=config['version'])
            hashes = {}
            for arch, source in [('linux-x64', args.x64), ('linux-arm64', args.arm64)]:
                check_elf(source, ARCHITECTURES[arch])
                target = stage / f'bin/{arch}/mozhi-lexer'
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, target)
                target.chmod(0o755)
                hashes[arch] = sha(target)
            (stage / 'SHA256SUMS').write_text(''.join(
                f'{digest}  bin/{arch}/mozhi-lexer\n' for arch, digest in hashes.items()))
            files = check_public_tree(stage)
            report.update(binary_sha256=hashes, release_files=files,
                          native_implementation_distributed=False)
            env = dict(os.environ, MOZHI_NO_AI='1', HOME=str(work / 'home'),
                       XDG_CONFIG_HOME=str(work / 'config'), NXC_CACHE_DIR=str(work / 'cache'))
            env.pop('NXC_TOKEN', None)
            env.pop('NXC_API', None)
            verify_binaries(stage, hashes, env)
            run([mz, '--no-ai', 'test'], stage, env)
            run([mz, '--no-ai', 'run', 'examples/demo.mz'], stage, env)
            run([mz, 'pkg', 'build', '.'], stage, env)
            archive = output / f'mozhi-lexer-{config["version"]}.mz.pkg.zip'
            shutil.move(stage / 'mozhi-lexer.mz.pkg.zip', archive)
            with zipfile.ZipFile(archive) as zipped:
                if any(name.endswith(('.rs', '.c', '.h')) or '/native/' in name for name in zipped.namelist()):
                    raise RuntimeError('Implementation source leaked into ZIP')
            consumer = work / 'local-consumer'
            consumer.mkdir()
            run([mz, 'install', archive, '--local'], consumer, env)
            verify_metadata(mz, stage, consumer, env)
            local_binary = consumer / '.mozhi/pkg/mozhi-lexer/bin/linux-x64/mozhi-lexer'
            if sha(local_binary) != hashes['linux-x64']:
                raise RuntimeError('Local binary install mismatch')
            run([local_binary, '--version'], consumer, env)
            check_public_tree(stage)
            tar_path = output / f'mozhi-lexer-{config["version"]}.tar.gz'
            with tarfile.open(tar_path, 'w:gz') as archive_tar:
                for relative in files:
                    archive_tar.add(stage / relative, arcname='mozhi-lexer/' + relative)
            if tar_path.stat().st_size > 4 * 1024 * 1024:
                raise RuntimeError('Binary package exceeds NxMirror 4 MiB compressed limit')
            report.update(local_verified=True, archive_sha256=sha(tar_path))
            if args.publish:
                auth = dict(env, NXC_TOKEN=os.environ['NXC_TOKEN'],
                            XDG_CONFIG_HOME=str(work / 'auth-config'))
                run([nxc, 'login', '--method', 'token'], work, auth)
                confirmation = run([nxc, 'pkg', 'push', stage], work, auth)
                pattern = r'Published ([a-zA-Z0-9_.-]+/mozhi-lexer) v' + re.escape(config['version']) + r'\b'
                match = re.search(pattern, confirmation)
                if not match:
                    raise RuntimeError('Registry did not confirm publication')
                reference = match.group(1) + '@' + config['version']
                report.update(published=True, reference=reference)
                report_path.write_text(json.dumps(report, indent=2) + '\n')
                consumer = work / 'cloud-consumer'
                consumer.mkdir()
                anonymous = dict(env, XDG_CONFIG_HOME=str(consumer / 'config'),
                                 NXC_CACHE_DIR=str(consumer / 'cache'))
                run([nxc, 'install', reference], consumer, anonymous)
                installed = consumer / 'nx_modules/mozhi-lexer'
                check_public_tree(installed)
                for relative in files:
                    if sha(installed / relative) != sha(stage / relative):
                        raise RuntimeError('Installed release content mismatch: ' + relative)
                verify_binaries(installed, hashes, anonymous)
                verify_metadata(mz, stage, consumer, anonymous)
                report.update(anonymous_install_verified=True,
                              lock=json.loads((consumer / 'nx_modules/mz-lock.json').read_text()))
            report['result'] = 'PASS'
    except Exception:
        report['result'] = 'FAIL'
        raise
    finally:
        report_path.write_text(json.dumps(report, indent=2) + '\n')
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
