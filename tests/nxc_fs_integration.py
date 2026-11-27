#!/usr/bin/env python3
"""Live nxc scaffold + local registry round trip; requires nxc, mz, Rust-built compiler.

No cloud writes or credentials. The registry below serves only our own built
archive; this is NOT evidence of compatibility with a live registry publication.
"""
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import threading

ROOT = Path(__file__).resolve().parent.parent


def run(*args, cwd, env):
    print('+', *map(str, args), flush=True)
    result = subprocess.run(list(map(str, args)), cwd=cwd, env=env, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    print(result.stdout, flush=True)
    if result.returncode:
        raise RuntimeError('Command failed: ' + str(args))
    return result.stdout


def main():
    output = Path(os.environ.get('NXC_TEST_OUTPUT') or tempfile.mkdtemp(prefix='mozhi-nxc-fs-')).resolve()
    output.mkdir(parents=True, exist_ok=True)
    if (output / 'fsdemo').exists():
        raise RuntimeError('Use a fresh NXC_TEST_OUTPUT directory')
    env = dict(os.environ, MOZHI_NO_AI='1')
    # Explicit isolation: never use an existing cloud login/token in this test.
    env.pop('NXC_TOKEN', None)
    env.pop('NXC_API', None)
    env['XDG_CONFIG_HOME'] = str(output / 'config')
    env['NXC_CACHE_DIR'] = str(output / 'cache')
    nxc = shutil.which('nxc')
    mz = shutil.which('mz')
    if not nxc or not mz:
        raise RuntimeError('Install nxc and @crossberryweb/mozhi first')
    run(nxc, '--help', cwd=output, env=env)
    run(nxc, 'pkg', 'create', 'fsdemo', cwd=output, env=env)
    package = output / 'fsdemo'
    fixture = ROOT / 'examples/fsdemo'
    for source in fixture.rglob('*'):
        if source.is_file():
            dest = package / source.relative_to(fixture)
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, dest)
    assert (package / 'package.toml').read_bytes() == (package / 'mozhi.toml').read_bytes()
    run(mz, '--no-ai', 'test', cwd=package, env=env)
    run(mz, '--no-ai', 'run', 'examples/demo.mz', cwd=package, env=env)
    run(mz, 'pkg', 'build', '.', '--native', cwd=package, env=env)
    binary = package / 'dist/release/fsdemo-tool'
    assert binary.read_bytes().startswith(b'\x7fELF'), 'Expected real Linux machine code'
    assert run(binary, cwd=package, env=env).strip() == '42'
    # nxc's registry format is tar.gz, not mz's local .mz.pkg.zip.
    # Include source AND the optional executable; no executable-as-module claim.
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode='w:gz') as archive:
        for source in sorted(package.rglob('*')):
            if source.is_file() and not source.name.endswith('.zip'):
                archive.add(source, arcname='fsdemo/' + source.relative_to(package).as_posix())
    payload = buf.getvalue()
    sha = hashlib.sha256(payload).hexdigest()
    (output / 'fsdemo-0.1.0.tar.gz').write_bytes(payload)
    requests = []

    class Registry(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            requests.append(self.path)
            if self.path == '/api/registry/mz/resolve/fsdemo/0.1.0':
                body = json.dumps(dict(name='fsdemo', owner='local', version='0.1.0',
                                       downloadUrl='/fsdemo.tar.gz', sha256=sha,
                                       size=len(payload), dependencies=[])).encode()
                mime = 'application/json'
            elif self.path == '/fsdemo.tar.gz':
                body = payload
                mime = 'application/gzip'
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header('Content-Type', mime)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    consumer = output / 'consumer'
    consumer.mkdir()
    with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Registry) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            local_env = dict(env, NXC_API='http://127.0.0.1:' + str(server.server_port))
            run(nxc, 'install', 'local/fsdemo@0.1.0', cwd=consumer, env=local_env)
        finally:
            server.shutdown()
            thread.join()
    assert '/fsdemo.tar.gz' in requests, 'nxc must download the archive'
    installed = consumer / 'nx_modules/fsdemo'
    lock = json.loads((consumer / 'nx_modules/mz-lock.json').read_text())
    assert lock['packages']['fsdemo']['sha256'] == sha
    assert (installed / 'src/mod.mz').read_bytes() == (package / 'src/mod.mz').read_bytes()
    installed_binary = installed / 'dist/release/fsdemo-tool'
    assert installed_binary.read_bytes() == binary.read_bytes()
    assert os.access(installed_binary, os.X_OK), 'nxc must retain executable permissions'
    assert run(installed_binary, cwd=consumer, env=env).strip() == '42'
    (consumer / 'main.mz').write_text(
        'import helper from "fsdemo"\n'
        'assert_eq(helper.roundtrip("local-test.txt", "filesystem import works"), "filesystem import works")\n'
        'assert_eq(helper.exists("local-test.txt"), true)\n'
        'assert_eq(helper.remove("local-test.txt"), true)\n'
        'assert_eq(helper.exists("local-test.txt"), false)\n'
        'echo("PASS: installed fsdemo source import and filesystem operations")\n')
    run(mz, '--no-ai', 'run', 'main.mz', cwd=consumer, env=env)
    report = dict(result='PASS', npm_version=run(mz, '--version', cwd=consumer, env=env).strip(),
                  archive_sha256=sha, registry='local test server; not a cloud publication',
                  verified=['live nxc scaffold', 'filesystem source tests', 'native release ELF',
                            'nxc checksum and lock', 'installed binary execution', 'nx_modules source import'],
                  limitation='Filesystem module is interpreted source; native numeric tool is separate.')
    (output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
