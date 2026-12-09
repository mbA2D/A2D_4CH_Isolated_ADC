"""Verify normal-only release contents, hashes and extracted update-tool imports."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from package_release import NAME,VERSION,TOOLS,DOCS,LICENSES,validate_normal_image


def verify(archive,expected_commit=None):
    expected={NAME+'/'+n for n in (['README.md','manifest.json','SHA256SUMS.txt','A2D_BoardConfig.h',
                                  'upload.local.json.example','requirements-upload.txt']+
                                  [NAME+'.'+ext for ext in ('bin','elf','hex','map')]+
                                  ['tools/'+n for n in TOOLS]+['docs/'+n for n in DOCS]+['licenses/'+n for n in LICENSES])}
    with zipfile.ZipFile(archive) as z:
        if len(z.namelist())!=len(expected) or set(z.namelist())!=expected:
            raise RuntimeError('Release ZIP differs from explicit normal-only whitelist')
        files={n[len(NAME)+1:]:z.read(n) for n in z.namelist()}
        manifest=json.loads(files['manifest.json'])
        if expected_commit and manifest['git_commit']!=expected_commit:raise RuntimeError('Wrong release commit')
        if manifest['firmware_flavor']!='normal' or manifest['diagnostic_build_included'] or manifest['identity_migration_build_included']:
            raise RuntimeError('Wrong firmware flavor in manifest')
        if set(manifest['files'])!=set(files)-{'manifest.json','SHA256SUMS.txt'}:raise RuntimeError('Manifest file set mismatch')
        for name,info in manifest['files'].items():
            if len(files[name])!=info['bytes'] or hashlib.sha256(files[name]).hexdigest()!=info['sha256']:
                raise RuntimeError('Manifest hash mismatch: '+name)
        sums={line.split('  ',1)[1]:line.split('  ',1)[0] for line in files['SHA256SUMS.txt'].decode().splitlines()}
        if set(sums)!=set(files)-{'SHA256SUMS.txt'}:raise RuntimeError('Internal checksum set mismatch')
        for name,digest in sums.items():
            if hashlib.sha256(files[name]).hexdigest()!=digest:raise RuntimeError('Internal checksum failed: '+name)
        image=files[NAME+'.bin'];validate_normal_image(image)
        for ext in ('bin','elf','map'):
            for marker in (b'DIAG:',b'SERV:',b'a2d_skew_',b'a2d_identity_service_migrate'):
                if marker in files[NAME+'.'+ext]:raise RuntimeError('Special-build symbol in '+ext)
        # Check every Intel HEX record and reconstruct the same application bytes.
        memory={};base=0
        for line in files[NAME+'.hex'].decode('ascii').splitlines():
            if not line.startswith(':'):raise RuntimeError('Malformed HEX')
            data=bytes.fromhex(line[1:])
            if sum(data)&255 or len(data)!=data[0]+5:raise RuntimeError('Invalid HEX checksum/length')
            address=int.from_bytes(data[1:3],'big');kind=data[3];payload=data[4:-1]
            if kind==4:base=int.from_bytes(payload,'big')<<16
            elif kind==0:
                for i,value in enumerate(payload):memory[base+address+i]=value
        if not memory or min(memory)!=0x08002000 or max(memory)>=0x0800f800:raise RuntimeError('HEX writes outside normal application')
        # objcopy BIN fills alignment holes between allocated sections with zero.
        reconstructed=bytes(memory.get(0x08002000+i,0) for i in range(len(image)))
        if reconstructed!=image:raise RuntimeError('HEX and BIN disagree')
        with tempfile.TemporaryDirectory(prefix='a2d-normal-release-') as temp:
            z.extractall(temp)  # Exact safe whitelist was checked before extraction.
            root=Path(temp)/NAME
            for script in ('usb_upload.py','device_snapshot.py','provision_identity.py'):
                result=subprocess.run([sys.executable,str(root/'tools'/script),'--help'],cwd=root,capture_output=True,text=True,timeout=10)
                if result.returncode or 'usage:' not in result.stdout:raise RuntimeError('Extracted updater failed: '+script)
            check=subprocess.run([sys.executable,'-c',"import sys;sys.path.insert(0,'tools');import rs485_client,device_identity,scpi_errors"],cwd=root,capture_output=True,text=True,timeout=10)
            if check.returncode:raise RuntimeError('Extracted normal client imports failed')
    print(json.dumps({'verified':str(archive),'files':len(files),'commit':manifest['git_commit'],
                      'bin_hex_match':True,'special_images_absent':True,'extracted_updater_checks':'passed'},indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('archive',type=Path);p.add_argument('--expected-commit')
    a=p.parse_args();verify(a.archive,a.expected_commit)
