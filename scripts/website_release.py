#!/usr/bin/env python3
"""Build deterministic 3.12 payloads/pins from real, natively tested binaries.
No download/publication, no source artifacts, no version relabeling.
"""
import argparse, hashlib, io, json, gzip, struct, tarfile
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
VERSION = '3.12.0'
TARGETS = {'linux-x86_64':62,'linux-aarch64':183}
ORIGIN = 'https://github.com/crossberry-in/mozhi-doc/releases/download/v3.12.0/'
def digest(b): return hashlib.sha256(b).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--input',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args(); a.output.mkdir(parents=True,exist_ok=True)
    release={'version':VERSION,'targets':{}}
    for target,machine in TARGETS.items():
        binary=(a.input/target/'mz').read_bytes()
        if binary[:7]!=b'\x7fELF\x02\x01\x01' or struct.unpack_from('<H',binary,18)[0]!=machine:
            raise SystemExit('Wrong or missing native runtime: '+target)
        # Cargo product/version checked and execution-tested on each native runner.
        files={f'{target}/bin/mz':binary,'common/LICENSE':(ROOT/'LICENSE').read_bytes()}
        for d in ['docs/native312','npm/native-notices']:
            for path in sorted((ROOT/d).iterdir()):
                if path.is_file(): files['common/'+('docs/' if d.startswith('docs') else '')+path.name]=path.read_bytes()
        manifest={'schema':1,'package':'admin/mozhi','version':VERSION,'files':[
            {'path':name,'size':len(b),'sha256':digest(b)} for name,b in sorted(files.items())]}
        files['manifest.json']=json.dumps(manifest,sort_keys=True).encode()
        filename=f'mozhi-{VERSION}-{target}.tar.gz'
        raw=io.BytesIO()
        with gzip.GzipFile(fileobj=raw,mode='wb',mtime=0,filename='') as gz:
            with tarfile.open(fileobj=gz,mode='w',format=tarfile.USTAR_FORMAT) as tar:
                for name,b in sorted(files.items()):
                    info=tarfile.TarInfo('mozhi/'+name); info.size=len(b); info.mode=0o755 if name.endswith('/bin/mz') else 0o644
                    tar.addfile(info,io.BytesIO(b))
        archive=raw.getvalue()
        if len(archive)>8<<20: raise SystemExit('archive too large')
        (a.output/filename).write_bytes(archive)
        release['targets'][target]={'version':VERSION,'url':ORIGIN+filename,'size':len(archive),'sha256':digest(archive)}
    (a.output/'website-release.json').write_text(json.dumps(release,indent=2)+'\n')
if __name__=='__main__':main()
