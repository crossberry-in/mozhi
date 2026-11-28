#!/usr/bin/env python3
"""Packaging and mocked publishing gates, no network or real credentials."""
import hashlib
import importlib.util
import json
import os
import urllib.error
from unittest import mock
from pathlib import Path
import struct
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
def load(name,path):
    spec=importlib.util.spec_from_file_location(name,ROOT/path)
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module);return module
package=load('mz_stage','scripts/mz_installer_package.py')
publisher=load('mz_pub','scripts/mz_nxc_publish.py')


class PackageTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup);self.root=Path(self.temp.name)
        self.binaries={}
        for target,machine in package.TARGETS.items():
            b=bytearray(64);b[:7]=b'\x7fELF\x02\x01\x01';struct.pack_into('<H',b,16,3);struct.pack_into('<H',b,18,machine)
            p=self.root/target;p.write_bytes(b);self.binaries[target]=p

    def stage(self,name='stage'):
        return package.stage(self.root/name,self.binaries,self.binaries)

    def test_exact_versions_checksums_and_deterministic_archives(self):
        a=self.stage();b=self.stage('stage2')
        self.assertEqual(a,b);self.assertFalse(a['published']);self.assertEqual(a['mozhi_version'],'3.11.0');self.assertEqual(a['installer_version'],'0.1.0')
        for record in [a['runtime'],*a['installer_transports']]:
            blob=(self.root/'stage'/record['filename']).read_bytes()
            self.assertEqual(hashlib.sha256(blob).hexdigest(),record['sha256'])
        with self.assertRaises(FileExistsError):self.stage()

    def test_wrong_architecture_and_size_caps(self):
        self.binaries['linux-x86_64']=self.binaries['linux-aarch64']
        with self.assertRaisesRegex(ValueError,'architecture'):self.stage()
        with self.assertRaisesRegex(ValueError,'4 MiB'):
            package.archive(self.root/'oversized.tar.gz', {'random': os.urandom(4*1024*1024+8192)})
        self.assertFalse((self.root/'oversized.tar.gz').exists())

    def test_missing_token_and_wrong_owner_never_publish(self):
        report=self.stage();path=self.root/'stage'/report['runtime']['filename'];staging=self.root/'stage/staging.json';calls=[]
        def api(route,**kw):calls.append(route);return {'success':True,'user':{'username':'not-admin'}}
        with self.assertRaisesRegex(RuntimeError,'missing'):publisher.publish_runtime(path,staging,'',api)
        self.assertEqual(calls,[])
        with self.assertRaisesRegex(RuntimeError,'owner'):publisher.publish_runtime(path,staging,'unit-test-not-a-secret',api)
        self.assertEqual(calls,['/api/auth/me'])

    def test_publication_requires_exact_confirmation_and_anonymous_metadata(self):
        report=self.stage();record=report['runtime'];staging=self.root/'stage/staging.json';path=self.root/'stage'/record['filename'];calls=[]
        def api(route,token=None,body=None):
            calls.append(route)
            if route=='/api/auth/me':return {'success':True,'user':{'username':'admin'}}
            if route=='/api/cloud/publish':
                self.assertEqual(body['version'],'3.11.0');self.assertEqual(body['name'],'mozhi');self.assertNotIn('token',body)
                return {'success':True,'artifact':{'owner':'admin','name':'mozhi','version':'3.11.0','sha256':record['sha256'],'size':record['size'],'visibility':'public','type':'package'}}
            self.assertIsNone(token)
            return {'success':True,'versions':[{'version':'3.11.0','sha256':record['sha256']}]}
        result=publisher.publish_runtime(path,staging,'unit-test-not-a-secret',api)
        self.assertTrue(result['published']);self.assertFalse(result['installer_published']);self.assertEqual(len(calls),3)
        with self.assertRaisesRegex(RuntimeError,'confirm'):
            publisher.publish_runtime(path,staging,'unit-test-not-a-secret',lambda *a,**kw: {'success':True,'user':{'username':'admin'}})

    def test_immutable_conflicts_stop_without_overwrite(self):
        with mock.patch.object(publisher.urllib.request, 'build_opener') as opener:
            opener.return_value.open.side_effect=urllib.error.HTTPError('https://nxmirror.netlify.app/api/cloud/publish',409,'conflict',None,None)
            with self.assertRaisesRegex(RuntimeError,'immutable version conflict'):
                publisher.api('/api/cloud/publish',token='unit-test-not-a-secret',body={})
            self.assertEqual(opener.return_value.open.call_count,1)

    def test_tampered_staging_never_contacts_registry(self):
        r=self.stage();path=self.root/'stage'/r['runtime']['filename'];path.write_bytes(b'corrupt')
        def forbidden(*a,**kw):self.fail('registry contacted after tampering')
        with self.assertRaisesRegex(RuntimeError,'mismatch'):
            publisher.publish_runtime(path,self.root/'stage/staging.json','unit-test-not-a-secret',forbidden)


if __name__=='__main__':unittest.main(verbosity=2)
