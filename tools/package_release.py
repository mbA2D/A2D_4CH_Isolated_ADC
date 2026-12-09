"""Package only normal firmware and explicit standard updater/document files."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import zipfile

ROOT=Path(__file__).resolve().parents[1]
VERSION='V5.7.0'
NAME='A2D_4CH_Isolated_ADC_'+VERSION
EXPECTED_SHA='b3bed8a0d2d6d8b8af1a68cb0c84a62a9ecc96a9cffaabc65a75b32600064432'
DOCS=('manual.md','updating-firmware.md','hardware-identity.md','release-notes-V5.7.0.md')
TOOLS=('usb_upload.py','device_snapshot.py','device_identity.py','provision_identity.py','scpi_errors.py','rs485_client.py')
LICENSES=('LICENSE','lib/A2D_Scpi/LICENSE','hal/LICENSE.md',
          'vendor/STM32CubeF1/Drivers/CMSIS/Device/ST/STM32F1xx/LICENSE.md',
          'vendor/STM32CubeF1/Drivers/CMSIS/LICENSE.txt',
          'vendor/STM32CubeF1/Drivers/STM32F1xx_HAL_Driver/LICENSE.md',
          'vendor/STM32CubeF1/Middlewares/ST/STM32_USB_Device_Library/License.md')


def digest(data):return hashlib.sha256(data).hexdigest()


def validate_normal_image(image):
    if len(image)!=46268 or digest(image)!=EXPECTED_SHA:
        raise RuntimeError('Image differs from the hardware-qualified normal V5.7.0 image')
    for forbidden in (b'DIAG:',b'SERV:',b'A2D_ADC_SKEW_DIAGNOSTIC',b'A2D_IDENTITY_MIGRATION'):
        if forbidden in image:raise RuntimeError('Special-build marker in normal firmware')
    if b'V5.7.0\0' not in image:raise RuntimeError('Wrong firmware version')


def linked_doc(path):
    text=path.read_text(encoding='utf-8')
    # Preserve one full manual; source reports remain reachable through tag links
    # without shipping their special-build sources or test images in this ZIP.
    def link(match):
        target=match[1]
        if '://' in target or target.startswith('#'):return match[0]
        file,sep,anchor=target.partition('#')
        resolved=(path.parent/file).resolve().relative_to(ROOT).as_posix()
        return ']('+f'https://github.com/mbA2D/A2D_4CH_Isolated_ADC/blob/{VERSION}/{resolved}'+(sep+anchor if sep else '')+')'
    return re.sub(r'\]\(([^)]+)\)',link,text).encode('utf-8')


def package(output,commit=None):
    output.mkdir(parents=True,exist_ok=True)
    commit=commit or subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip()
    if not re.fullmatch('[0-9a-f]{40}',commit):raise ValueError('Expected a full Git commit hash')
    image=(ROOT/'build/release/firmware.bin').read_bytes();validate_normal_image(image)
    cache=(ROOT/'build/release/CMakeCache.txt').read_text(encoding='utf-8')
    for flag in ('A2D_IDENTITY_MIGRATION_SERVICE','A2D_SKEW_DIAGNOSTIC'):
        if f'{flag}:BOOL=OFF' not in cache:raise RuntimeError('Normal build option must be explicitly disabled: '+flag)
    files={}
    for extension in ('bin','elf','hex','map'):
        files[NAME+'.'+extension]=(ROOT/f'build/release/firmware.{extension}').read_bytes()
    files['A2D_BoardConfig.h']=(ROOT/'A2D_BoardConfig.h').read_bytes()
    files['upload.local.json.example']=(ROOT/'upload.local.json.example').read_bytes()
    files['requirements-upload.txt']=b'pyserial==3.5\n'
    for name in TOOLS:files['tools/'+name]=(ROOT/'tools'/name).read_bytes()
    for name in DOCS:files['docs/'+name]=linked_doc(ROOT/'docs'/name)
    for name in LICENSES:files['licenses/'+name]=(ROOT/name).read_bytes()
    files['README.md']=f'''# A2D 4CH Isolated ADC {VERSION}

This package contains only the normal application image. No diagnostic or
one-time identity-migration build is included. One common image reads each
unit's provisioned identity; ordinary updates do not renumber devices.

RS485: 230400 baud, 8N1. Addresses are 1–32; address 0 is a restricted silent
broadcast. Update the controller and every bus peer together. Read
`docs/manual.md`, `docs/updating-firmware.md` and the release notes first.

The application starts at 0x08002000 and ends before the settings journal at
0x0800F800. This package requires the existing Maple bootloader; it does not
install or replace it. Do not mass erase calibration/identity storage.

Install Python 3, the Maple DFU driver and the separately distributed DFU tools
as described in the update guide. Then run:

```powershell
python -m pip install -r requirements-upload.txt
python tools/usb_upload.py --binary {NAME}.bin --version {VERSION}
```

First copy `upload.local.json.example` to `upload.local.json` and replace every
placeholder with the selected unit's exact COM port, current instrument serial,
USB chip UID and DFU executable paths. Close serial monitors and stop RS485
traffic before updating. The uploader checks identity/path, records live and
stored settings, reloads saved settings and verifies them after the update.
Unsaved RAM settings are discarded; back them up first if needed.

Use an existing legacy serial or current YYWWNNN serial exactly as the device
reports it. New manufacturing identities are provisioned with the standard
helper and explicitly finalized with `--lock`; no unlock command is provided.
See the manufacturing guide for details.

Source/tag: https://github.com/mbA2D/A2D_4CH_Isolated_ADC/tree/{VERSION}
Commit: {commit}
Normal BIN SHA-256: {EXPECTED_SHA}

`manifest.json` records the exact files and hashes. Licenses are under
`licenses/`. Links to supporting reports point to the matching GitHub source
tag; diagnostic source/history is not required for normal firmware updates.
'''.encode('utf-8')
    manifest={'version':VERSION,'git_commit':commit,'tag':VERSION,'release_date':'2026-12-09',
              'firmware_flavor':'normal','diagnostic_build_included':False,'identity_migration_build_included':False,
              'rs485_baud':230400,'application_origin':'0x08002000','application_limit_exclusive':'0x0800F800',
              'binary_sha256':EXPECTED_SHA,'binary_bytes':len(image),
              'files':{name:{'sha256':digest(data),'bytes':len(data)} for name,data in sorted(files.items())}}
    files['manifest.json']=(json.dumps(manifest,indent=2)+'\n').encode('utf-8')
    files['SHA256SUMS.txt']=''.join(f'{digest(data)}  {name}\n' for name,data in sorted(files.items())).encode('ascii')
    # No globbing of build outputs: only the fixed release whitelist can enter.
    for name in files:
        if any(part in ('diagnostic','service','identity-migration-service','adc-skew-diagnostic') for part in Path(name).parts):
            raise RuntimeError('Special-build path in release package')
    archive=output/(NAME+'.zip')
    with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED,compresslevel=9) as z:
        for name,data in sorted(files.items()):
            info=zipfile.ZipInfo(NAME+'/'+name,(2026,12,9,0,0,0));info.compress_type=zipfile.ZIP_DEFLATED
            info.external_attr=0o100644<<16;z.writestr(info,data)
    standalone=output/(NAME+'.bin');standalone.write_bytes(image)
    qualification=output/'V5.7.0-qualification.json'
    qualification.write_bytes((ROOT/'docs/V5.7.0-release-qualification.json').read_bytes())
    sums=''.join(f'{digest(p.read_bytes())}  {p.name}\n' for p in (standalone,archive,qualification))
    (output/'SHA256SUMS.txt').write_text(sums,encoding='ascii')
    print(json.dumps({'commit':commit,'archive':str(archive),'files':len(files),'bin_sha256':EXPECTED_SHA,
                      'assets':[p.name for p in (standalone,archive,qualification)]+['SHA256SUMS.txt']},indent=2))
    return archive


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',type=Path,default=ROOT/'build/distribution/V5.7.0')
    parser.add_argument('--commit')
    args=parser.parse_args();package(args.output,args.commit)
