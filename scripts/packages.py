#!/usr/bin/env python3
"""Verify pkgs/ locally; --publish explicitly writes to the NxMirror registry."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parent.parent
FOLDERS = ('fs', 'text', 'math')


def run(args, cwd, env, ok=True):
    print('+', *map(str, args), flush=True)
    result = subprocess.run(list(map(str, args)), cwd=cwd, env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, timeout=180)
    print(result.stdout, flush=True)
    if (result.returncode == 0) != ok:
        raise RuntimeError('Unexpected command result: ' + str(args))
    return result.stdout


def verify_import(mz, package, consumer, env):
    """Run the same assertions through the installed package name, not a relative source path."""
    name = tomllib.loads((package / 'package.toml').read_text())['package']['name']
    tests = sorted((package / 'tests').glob('*.test.mz'))
    if not tests:
        raise RuntimeError('Every package must have assertions')
    for index, test in enumerate(tests):
        source = test.read_text()
        if '"../src/mod.mz"' not in source:
            raise RuntimeError('Smoke test must import the entry module')
        script = consumer / ('smoke-' + str(index) + '.mz')
        script.write_text(source.replace('"../src/mod.mz"', json.dumps(name)))
        run([mz, '--no-ai', 'run', script.name], consumer, env)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--only', choices=('all', *FOLDERS), default='all')
    parser.add_argument('--publish', action='store_true', help='Publish immutable versions using NXC_TOKEN')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    report_path = output / 'packages-report.json'
    if report_path.exists():
        raise RuntimeError('Use a fresh output directory to preserve previous deployment records')
    mz = shutil.which('mz')
    if not mz:
        raise RuntimeError('Install @crossberryweb/mozhi first')
    nxc = shutil.which('nxc')
    if args.publish and (not nxc or not os.environ.get('NXC_TOKEN', '').strip()):
        raise RuntimeError('Publishing requires nxc and the NXC_TOKEN secret')
    folders = FOLDERS if args.only == 'all' else (args.only,)
    report = {'result': 'RUNNING', 'publish_requested': args.publish, 'packages': []}
    try:
        with tempfile.TemporaryDirectory(prefix='mozhi-packages-') as tmp:
            work = Path(tmp)
            env = dict(os.environ, MOZHI_NO_AI='1', HOME=str(work / 'home'))
            env.pop('NXC_TOKEN', None)
            env.pop('NXC_API', None)
            env['XDG_CONFIG_HOME'] = str(work / 'anonymous-config')
            env['NXC_CACHE_DIR'] = str(work / 'cache')
            staged = []
            # Verify ALL selected packages before the first registry write.
            for folder in folders:
                source = ROOT / 'pkgs' / folder
                package = work / 'packages' / folder
                shutil.copytree(source, package)
                if (package / 'package.toml').read_bytes() != (package / 'mozhi.toml').read_bytes():
                    raise RuntimeError('Keep manifests synchronized: ' + folder)
                manifest = tomllib.loads((package / 'package.toml').read_text())
                name, version = (manifest['package'][key] for key in ('name', 'version'))
                run([mz, 'pkg', 'check', '.'], package, env)
                run([mz, '--no-ai', 'test'], package, env)
                run([mz, '--no-ai', 'run', 'examples/demo.mz'], package, env)
                # Check documented failure cases really exit nonzero.
                errors = {'math': ['tool.mean([])', 'tool.clamp(1, 5, 2)'],
                          'text': ['tool.repeat_text("x", -1)', 'tool.repeat_text("x", 1.5)']}
                for expression in errors.get(folder, []):
                    script = package / 'invalid.mz'
                    script.write_text('import tool from "./src/mod.mz"\n' + expression + '\n')
                    run([mz, '--no-ai', 'run', script.name], package, env, ok=False)
                    script.unlink()
                run([mz, 'pkg', 'build', '.'], package, env)
                archive = package / (name + '.mz.pkg.zip')
                artifact = output / (name + '-' + version + '.mz.pkg.zip')
                shutil.move(archive, artifact)
                consumer = work / ('local-' + folder)
                consumer.mkdir()
                run([mz, 'install', artifact, '--local'], consumer, env)
                verify_import(mz, package, consumer, env)
                item = {'name': name, 'version': version, 'local_verified': True,
                        'archive_sha256': hashlib.sha256(artifact.read_bytes()).hexdigest(),
                        'published': False, 'anonymous_install_verified': False}
                report['packages'].append(item)
                staged.append((package, item))
            if args.publish:
                auth = dict(env, NXC_TOKEN=os.environ['NXC_TOKEN'],
                            XDG_CONFIG_HOME=str(work / 'auth-config'))
                run([nxc, 'login', '--method', 'token'], work, auth)
                for package, item in staged:
                    # Never overwrite, delete, silently skip conflicts, or auto-bump versions.
                    text = run([nxc, 'pkg', 'push', package], work, auth)
                    pattern = r'Published ([a-zA-Z0-9_.-]+/' + re.escape(item['name']) + r') v' + re.escape(item['version']) + r'\b'
                    match = re.search(pattern, text)
                    if not match:
                        raise RuntimeError('Missing publication confirmation')
                    item.update(published=True, reference=match.group(1) + '@' + item['version'])
                    report_path.write_text(json.dumps(report, indent=2) + '\n')
                    consumer = work / ('cloud-' + item['name'])
                    consumer.mkdir()
                    anonymous = dict(env, XDG_CONFIG_HOME=str(consumer / 'config'),
                                     NXC_CACHE_DIR=str(consumer / 'cache'))
                    run([nxc, 'install', item['reference']], consumer, anonymous)
                    installed = consumer / 'nx_modules' / item['name']
                    if (installed / 'src/mod.mz').read_bytes() != (package / 'src/mod.mz').read_bytes():
                        raise RuntimeError('Installed module differs from release source')
                    verify_import(mz, package, consumer, anonymous)
                    item['anonymous_install_verified'] = True
                    report_path.write_text(json.dumps(report, indent=2) + '\n')
            report['result'] = 'PASS'
    except Exception:
        report['result'] = 'FAIL'
        raise
    finally:
        report_path.write_text(json.dumps(report, indent=2) + '\n')
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
