#!/usr/bin/env python3
"""Publish ONLY the verified Mozhi schema-1 runtime artifact to admin/mozhi.
Uses documented NxMirror API. NXC_TOKEN is read from Actions env only, never logged
or embedded. Installer publication is deliberately blocked pending a verified NXC
native executable/PATH package specification. No overwrite/unpublish/auto-bump.
"""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import urllib.error
import urllib.request

ORIGIN = 'https://nxmirror.netlify.app'


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def api(path, token=None, body=None):
    # Publisher credentials must never follow any redirect to storage or elsewhere.
    headers = {'Accept': 'application/json'}
    if token:
        headers['Authorization'] = 'Bearer '+token
    raw = None if body is None else json.dumps(body).encode()
    if raw is not None:
        headers['Content-Type'] = 'application/json'
    request = urllib.request.Request(ORIGIN+path, data=raw, headers=headers)
    try:
        with urllib.request.build_opener(NoRedirect()).open(request, timeout=60) as r:
            data = r.read(1024*1024+1)
            if len(data) > 1024*1024:
                raise RuntimeError('NXC response too large')
            return json.loads(data)
    except urllib.error.HTTPError as e:
        if e.code == 409:
            raise RuntimeError('NXC immutable version conflict; publication stopped') from None
        raise RuntimeError(f'NXC HTTP {e.code}; publication stopped') from None
    except (urllib.error.URLError, ValueError):
        raise RuntimeError('NXC HTTPS/JSON request failed; no response body logged') from None


def publish_runtime(path, staging, token, transport=api):
    if not token or '\n' in token or '\r' in token:
        raise RuntimeError('NXC_TOKEN is missing or invalid; configure the Actions secret')
    report = json.loads(Path(staging).read_text())
    data = Path(path).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    expected = report['runtime']
    if report['mozhi_version'] != '3.11.0' or len(data) > 4*1024*1024 or len(data) != expected['size'] or digest != expected['sha256'] or Path(path).name != expected['filename']:
        raise RuntimeError('staged runtime identity/size/SHA256 mismatch')
    me = transport('/api/auth/me', token=token)
    if me.get('success') is not True or me.get('user', {}).get('username') != 'admin':
        raise RuntimeError('NXC owner is not admin; publication stopped')
    # Server enforces immutable names/versions with HTTP 409. No overwrite flag.
    result = transport('/api/cloud/publish', token=token, body={
        'type': 'package', 'name': 'mozhi', 'version': '3.11.0', 'filename': Path(path).name,
        'visibility': 'public', 'description': 'Mozhi 3.11.0 experimental native scalar runtime, Linux x86_64/ARM64; not full-language feature parity.',
        'license': 'MIT', 'tags': ['mozhi', 'native', 'experimental'],
        'base64': base64.b64encode(data).decode(), 'sha256': digest})
    artifact = result.get('artifact', {})
    if result.get('success') is not True or any(artifact.get(k) != v for k,v in {
        'owner': 'admin', 'name': 'mozhi', 'version': '3.11.0', 'sha256': digest,
        'size': len(data), 'visibility': 'public', 'type': 'package'}.items()):
        raise RuntimeError('NXC did not confirm exact expected publication; inspect registry before retrying')
    detail = transport('/api/registry/package/admin/mozhi')
    versions = [v for v in detail.get('versions', []) if v.get('version') == '3.11.0']
    if detail.get('success') is not True or len(versions) != 1 or versions[0].get('sha256') != digest:
        raise RuntimeError('Publication returned success, but anonymous metadata verification failed')
    return {'published': True, 'reference': 'admin/mozhi@3.11.0', 'sha256': digest,
        'installer_published': False, 'anonymous_metadata_verified': True,
        'limitation': 'Anonymous install/runtime execution must be verified separately; this is not proof nxc exposes installer binaries.'}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runtime', type=Path, required=True)
    p.add_argument('--staging', type=Path, required=True)
    p.add_argument('--receipt', type=Path, required=True)
    a = p.parse_args()
    if a.receipt.exists():
        p.error('receipt exists; refusing overwrite')
    result = publish_runtime(a.runtime, a.staging, os.environ.get('NXC_TOKEN', ''))
    a.receipt.write_text(json.dumps(result, indent=2)+'\n')
    print('Confirmed admin/mozhi@3.11.0 publication; receipt written. Installer NOT published.')


if __name__ == '__main__':
    main()
