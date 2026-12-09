"""Program and verify manufacturing identity; explicitly lock it with --lock."""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import serial
from serial.tools import list_ports
from device_identity import revisions, validate_serial

def provision(port, device_serial, usb_serial, expected_location=None, *, hardware_revision=None, lock=False):
    validate_serial(device_serial)
    descriptor=next((p for p in list_ports.comports() if p.device==port),None)
    if descriptor is None or descriptor.serial_number!=usb_serial:
        raise RuntimeError('USB identity mismatch; refusing to open the port')
    if expected_location and descriptor.location!=expected_location:
        raise RuntimeError('USB path changed; refusing provisioning')
    with serial.Serial(port,115200,timeout=2,write_timeout=2) as connection:
        def query(line):
            connection.write(line.encode()+b'\n')
            return connection.readline().decode('ascii').strip()
        before=query('*IDN?')
        fields=before.split(',')
        if len(fields)!=4 or fields[:2]!=['A2D Electronics','4CH Isolated ADC']:
            raise RuntimeError('Unexpected identity; refusing to overwrite it')
        version, _ = revisions(before)
        numbered_version = tuple(map(int, version[1:].split('.')))
        explicit_lock = numbered_version >= (5, 6, 0)
        if lock and not explicit_lock:
            raise RuntimeError('Explicit manufacturing lock requires firmware V5.6.0 or later')
        locked_before = False
        if explicit_lock:
            status = query('SYST:SER:LOCK?')
            if status not in ('0','1'):
                raise RuntimeError('Invalid identity lock status')
            locked_before = status == '1'
        elif fields[2] not in ('UNASSIGNED',device_serial):
            raise RuntimeError('Unexpected identity; refusing to overwrite it')
        if numbered_version >= (5, 5, 0) and not locked_before:
            validate_serial(device_serial, allow_legacy=False)
        elif numbered_version < (5, 5, 0) and len(device_serial) != 4:
            raise RuntimeError('YYWWNNN serials require firmware V5.5.0 or later')
        command = 'SYST:SER:SET '+device_serial
        if numbered_version >= (5, 4, 0):
            if not hardware_revision or not re.fullmatch(r'[0-9]+\.[0-9]+', hardware_revision):
                raise RuntimeError('Hardware revision is required for identity provisioning')
            major, minor = map(int, hardware_revision.split('.'))
            if not 1 <= major <= 65535 or not 0 <= minor <= 65535:
                raise RuntimeError('Hardware revision is out of range')
            hardware_revision = f'{major}.{minor}'
            command += ','+hardware_revision
        queued_errors = numbered_version >= (5, 0, 0)
        expected_revision = f'FW:{version} HW:{hardware_revision}' if numbered_version >= (5, 4, 0) else fields[3]
        expected = fields[:2]+[device_serial,expected_revision]
        if locked_before and fields != expected:
            raise RuntimeError('Identity locked; requested serial/hardware differ')
        if locked_before:
            if lock:
                connection.write(b'*CLS\n')
        elif queued_errors:
            connection.write(b'*CLS\n')
            connection.write((command+'\n').encode('ascii'))
            status = query('SYST:ERR?')
            if status != '0,"No error"':
                raise RuntimeError('Persistent serial provisioning failed: '+status)
        elif query(command)!='OK':
            raise RuntimeError('Persistent serial provisioning failed')
        after=query('*IDN?')
        if after.split(',')!=expected:
            raise RuntimeError('Programmed serial did not read back correctly')
        if lock:
            connection.write(b'SYST:SER:LOCK\n')
            status=query('SYST:ERR?')
            if status != '0,"No error"':
                raise RuntimeError('Manufacturing identity lock failed: '+status)
        connection.write(b'*RST\n')
        restored=query('*IDN?')
        if restored!=after:
            raise RuntimeError('Programmed serial did not survive settings reload')
        if queued_errors and query('SYST:ERR?') != '0,"No error"':
            raise RuntimeError('Settings reload reported an error')
        locked_after = None
        if explicit_lock:
            status=query('SYST:SER:LOCK?')
            if status != ('1' if lock or locked_before else '0'):
                raise RuntimeError('Identity lock did not survive settings reload')
            locked_after = status == '1'
    return {'time_utc':datetime.now(timezone.utc).isoformat(),'port':port,'usb_serial':usb_serial,
            'usb_location':descriptor.location,'before':before,'after':after,'after_reset':restored,
            'locked':locked_after,'lock_requested':lock,'passed':True}

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port',required=True)
    parser.add_argument('--serial',required=True,help='YYWWNNN: ISO week-year/week and weekly sequence 001-999')
    parser.add_argument('--usb-serial',required=True)
    parser.add_argument('--hardware-revision',help='Actual PCB major.minor; required for V5.4.0 and later')
    parser.add_argument('--lock',action='store_true',help='Finalize manufacturing by setting the persistent identity lock after verification (V5.6+)')
    parser.add_argument('--output',type=Path)
    args=parser.parse_args()
    result=provision(args.port,args.serial,args.usb_serial,hardware_revision=args.hardware_revision,lock=args.lock)
    if args.output:args.output.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2))
