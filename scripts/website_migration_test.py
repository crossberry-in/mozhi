#!/usr/bin/env python3
"""Real compiled installer + original 3.10/native 3.12 lifecycle on native Linux.
No language/compiler changes, test-only URL overrides or unverified execution.
"""
import hashlib, io, json, os, pathlib, platform, subprocess, sys, tarfile, tempfile, urllib.request
ROOT=pathlib.Path(__file__).resolve().parents[1]
URL='https://registry.npmjs.org/@crossberryweb/mozhi/-/mozhi-3.10.0.tgz'
ARCHIVE_SHA='5d445c1e43b73d59bda1e2ae9bf64fda7fe2831f0e483615709b10eeeca8f262'
TARGET={'x86_64':('x86_64','caf0da617fb956f761457bb847a120197f648253e51c51e735d3191dc256b6ca'),'aarch64':('arm64','8ea049fb90cf8d7f02e8a17427830c1639262e4c7a7607aa27cb6a4c1505945b')}
def digest(b):return hashlib.sha256(b).hexdigest()
def main():
    installer=pathlib.Path(sys.argv[1]).resolve();arch,sha=TARGET[platform.machine()]
    with urllib.request.urlopen(URL,timeout=60) as response:data=response.read(16777217)
    assert len(data)==8097555 and digest(data)==ARCHIVE_SHA
    with tarfile.open(fileobj=io.BytesIO(data),mode='r:gz') as tar:
        old=tar.extractfile('package/bin/mozhi-linux-'+arch).read();terms=tar.extractfile('package/LICENSE').read()
    assert digest(old)==sha and digest(terms)=='8015faa96f4668fcaeb70be04f853fab71999b804f6c7edb0ae5d859b03d7216'
    def run(args,env,ok=True):
        p=subprocess.run([str(a) for a in args],env=env,text=True,capture_output=True,timeout=150)
        if ok and p.returncode:raise AssertionError(p.stdout+p.stderr)
        if not ok and not p.returncode:raise AssertionError('unexpected success: '+p.stdout)
        return p.stdout+p.stderr
    for action in ['migrate','install','update']:
      with tempfile.TemporaryDirectory(prefix='mozhi migration native ') as temp:
        home=pathlib.Path(temp);store=home/'.local/share/mozhi-website';generation=store/'releases/3.10.0.Abc12345';generation.mkdir(parents=True)
        binary=generation/'mz';binary.write_bytes(old);binary.chmod(0o700);(generation/'LICENSE').write_bytes(terms)
        receipt=('mozhi-website-installer-v1\n3.10.0\n'+arch+'\n'+sha+'\n').encode();(generation/'receipt').write_bytes(receipt)
        (store/'.owner').write_text('mozhi-website-installer-v1\n');(store/'current').symlink_to('releases/3.10.0.Abc12345')
        (home/'.local/bin').mkdir(parents=True);link=home/'.local/bin/mz';original_link='../share/mozhi-website/current/mz';link.symlink_to(original_link)
        env={**os.environ,'HOME':str(home),'PATH':str(home/'.local/bin')+':'+os.environ['PATH']}
        # This legacy program is executed ONLY after known official SHA256 passes.
        assert run([link,'--version'],env).strip()=='Mozhi 3.10.0'
        before=run([installer,'status'],env);assert 'Legacy website installer v1' in before and '3.10.0' in before and 'SHA256 verified' in before
        run([installer,action],env)
        status=run([installer,'status'],env)
        for field in ['Installation state: Installed and verified','Release version: 3.12.0','Binary location:','Integrity status:','Runtime verification status: Passed','Installation type: Native','Version: 3.12.0','Architecture:','Binary path:','Ownership:','Integrity verification:','Update availability:']:assert field in status
        assert digest(binary.read_bytes())==sha and (generation/'receipt').read_bytes()==receipt
        assert str(link.readlink())!=original_link
        actual=run([link,'--version'],env).strip();assert actual=='Mozhi 3.12.0 (experimental native)'
        print('Observed native runtime version on '+platform.machine()+': '+actual)
        hello=home/'hello.mz';hello.write_text('echo("migration native verified")')
        assert run([link,'run',hello],env).strip()=='migration native verified'
        native=home/'.local/share/mozhi-native';current=(native/'current').readlink()
        releases=set((native/'releases').iterdir())
        run([link,'update'],env) # compiled dispatcher, not a language change
        run([installer,'migrate'],env) # idempotent no-op once native
        assert (native/'current').readlink()==current and set((native/'releases').iterdir())==releases
        assert digest(binary.read_bytes())==sha
        # The retained legacy runtime remains executable independently.
        assert run([binary,'--version'],env).strip()=='Mozhi 3.10.0'
        run([installer,'uninstall'],env);assert not link.exists() and binary.exists() and hello.exists()
    # Existing native 0.2 receipts/layout are upgraded too, without repackaging mz.
    with tempfile.TemporaryDirectory(prefix='mozhi native upgrade ') as temp:
        home=pathlib.Path(temp);target='linux-aarch64' if arch=='arm64' else 'linux-x86_64'
        # Build the exact original raw-runtime receipt/layout from the immutable
        # approved archive; do not accidentally retest the new dispatcher layout.
        meta=json.loads((ROOT/'site/lib/install-release.json').read_text());pin=meta['targets'][target]
        archive=(ROOT/'site/public/install'/f'mozhi-3.12.0-{target}.tar.gz').read_bytes()
        assert len(archive)==pin['size'] and digest(archive)==pin['sha256']
        store=home/'.local/share/mozhi-native';release_name='3.12.0-'+pin['sha256'][:16]+'-abc123';generation=store/'releases'/release_name;generation.mkdir(parents=True)
        files={}
        with tarfile.open(fileobj=io.BytesIO(archive),mode='r:gz') as tar:
            for member in tar:
                assert member.isfile() and not pathlib.PurePosixPath(member.name).is_absolute() and '..' not in pathlib.PurePosixPath(member.name).parts
                if member.name=='mozhi/manifest.json':continue
                prefix='mozhi/common/' if member.name.startswith('mozhi/common/') else 'mozhi/'+target+'/'
                assert member.name.startswith(prefix);name=member.name[len(prefix):]
                content=tar.extractfile(member).read();dest=generation/name;dest.parent.mkdir(parents=True,exist_ok=True);dest.write_bytes(content);dest.chmod(member.mode)
                files[name]=digest(content)
        (generation/'.mz-receipt.json').write_text(json.dumps({'installer':'admin/mz-installer','version':'3.12.0','archive_sha256':pin['sha256'],'files':files}))
        (store/'.owner').write_text('admin/mz-installer schema 1\n');(store/'current').symlink_to('releases/'+release_name)
        (home/'.local/bin').mkdir(parents=True);(home/'.local/bin/mz').symlink_to(store/'current/bin/mz')
        env={**os.environ,'HOME':str(home)}
        assert 'original layout' in run([installer,'status'],env)
        run([installer,'update'],env)
        assert 'Native binary installer' in run([installer,'status'],env)
        run([home/'.local/bin/mz','update'],env);run([installer,'uninstall'],env)
    print('Real native legacy migrate/install/update, retained old binary, native upgrade, status, mz update and uninstall passed: '+platform.machine())
if __name__=='__main__':main()
