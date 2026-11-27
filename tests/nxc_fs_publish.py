#!/usr/bin/env python3
"""Explicit cloud publication followed by anonymous install/import verification.

Requires NXC_TOKEN in the environment; never embeds or prints credentials.
Run nxc_fs_integration.py first with the same NXC_TEST_OUTPUT.
"""
import json
import os
from pathlib import Path
import re
import shutil
import tempfile

from nxc_fs_integration import run


def main():
    output = Path(os.environ['NXC_TEST_OUTPUT']).resolve()
    report = json.loads((output / 'verification.json').read_text())
    if report.get('result') != 'PASS':
        raise RuntimeError('Local build/install verification must pass first')
    if not os.environ.get('NXC_TOKEN', '').strip():
        raise RuntimeError('Set the NXC_TOKEN Actions secret before publishing')
    nxc, mz = shutil.which('nxc'), shutil.which('mz')
    if not nxc or not mz:
        raise RuntimeError('Install nxc and mz first')
    env = dict(os.environ, MOZHI_NO_AI='1')
    env.pop('NXC_API', None)  # Publish only to the official configured test site.
    env['XDG_CONFIG_HOME'] = str(output / 'publish-config')
    run(nxc, 'whoami', cwd=output, env=env)
    # Immutable version conflicts are errors; never overwrite or auto-bump.
    published = run(nxc, 'pkg', 'push', str(output / 'fsdemo'), cwd=output, env=env)
    match = re.search(r'Published ([a-zA-Z0-9_.-]+/fsdemo) v(0\.1\.0)\b', published)
    if not match:
        raise RuntimeError('Registry did not confirm the expected publication')
    reference = match.group(1) + '@' + match.group(2)
    with tempfile.TemporaryDirectory(prefix='mozhi-live-consumer-') as tmp:
        consumer = Path(tmp)
        anonymous = dict(env)
        anonymous.pop('NXC_TOKEN', None)
        anonymous['XDG_CONFIG_HOME'] = str(consumer / 'config')
        anonymous['NXC_CACHE_DIR'] = str(consumer / 'cache')
        run(nxc, 'install', reference, cwd=consumer, env=anonymous)
        installed = consumer / 'nx_modules/fsdemo'
        binary = installed / 'dist/release/fsdemo-tool'
        assert binary.read_bytes().startswith(b'\x7fELF')
        assert binary.read_bytes() == (output / 'fsdemo/dist/release/fsdemo-tool').read_bytes()
        assert run(binary, cwd=consumer, env=anonymous).strip() == '42'
        assert (installed / 'src/mod.mz').read_bytes() == (output / 'fsdemo/src/mod.mz').read_bytes()
        shutil.copyfile(output / 'consumer/main.mz', consumer / 'main.mz')
        run(mz, '--no-ai', 'run', 'main.mz', cwd=consumer, env=anonymous)
        lock = json.loads((consumer / 'nx_modules/mz-lock.json').read_text())
    result = dict(result='PASS', reference=reference, registry='https://nxmirror.netlify.app',
                  verified=['cloud publication', 'anonymous clean install', 'filesystem source import',
                            'native executable byte equality and execution'],
                  lock=lock,
                  limitation='Filesystem helpers are source modules, not native binary imports.')
    (output / 'live-verification.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
