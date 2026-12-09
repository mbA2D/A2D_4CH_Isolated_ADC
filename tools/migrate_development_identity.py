"""Migrate the two approved development identities using the separate USB service image.

Install build/identity-migration-service/firmware.bin first, with the normal
uploader and existing serial. This helper changes only the approved identity.
Reinstall build/release/firmware.bin afterward using the new serial.
"""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import struct
import zlib

from serial.tools import list_ports
from device_snapshot import identify
from scpi_errors import parse_error

MAPPING = {'0001': ('4976386E3659', '2650001'), '0003': ('4977386D3659', '2650002')}
SERVICE = 'A2D_IDENTITY_MIGRATION_20261208'


def decode_record(text, *, allow_legacy=False):
    try:
        raw = bytes.fromhex(text)
    except ValueError as error:
        raise RuntimeError('Invalid service record hex') from error
    if len(raw) != 60:
        raise RuntimeError('Settings record must contain exactly 60 bytes')
    magic, sequence = struct.unpack_from('<II', raw)
    address, hardware, serial, crc, commit = struct.unpack_from('<IIIII', raw, 40)
    legacy = allow_legacy and magic == 0x35444341
    if (magic != 0x36444341 and not legacy) or crc != zlib.crc32(raw[:52]) or commit != 0xc0dec0de:
        raise RuntimeError('Invalid settings marker, CRC or commit')
    if not 1 <= address <= 32 or not hardware >> 16:
        raise RuntimeError('Invalid stored address/hardware')
    if serial == 0xffffffff or (not legacy and not serial & 0x40000000):
        raise RuntimeError('Identity must remain assigned and locked')
    return {'hex': raw.hex(), 'sequence': sequence, 'address': address,
            'hardware': hardware, 'serial_word': serial | (0x40000000 if legacy else 0), 'unchanged_bytes': raw[8:48].hex()}


def active_record(records):
    delta = (records[1]['sequence'] - records[0]['sequence']) & 0xffffffff
    return records[1] if 0 < delta < 0x80000000 else records[0]


def verify_migrated(before, after, target):
    baseline = active_record(before)
    expected_word = int(target) | 0xc0000000
    for record in after:
        if record['serial_word'] != expected_word or record['unchanged_bytes'] != baseline['unchanged_bytes']:
            raise RuntimeError('Migration changed calibration/address/hardware or failed to lock both copies')


def run(args):
    uid, target = MAPPING[args.previous_serial]
    baseline = json.loads(args.baseline.read_text(encoding='utf-8'))[args.previous_serial]
    if baseline['usb_serial'] != uid:
        raise RuntimeError('Baseline UID does not match the approved unit')
    ports = [p for p in list_ports.comports() if p.serial_number == uid]
    if len(ports) != 1 or ports[0].location != baseline['usb_location']:
        raise RuntimeError('Expected unit is not present at its verified hub location')
    args.output.mkdir(parents=True, exist_ok=True)
    report = {'started_utc': datetime.now(timezone.utc).isoformat(), 'previous_serial': args.previous_serial,
              'new_serial': target, 'usb_chip_id': uid, 'usb_location': ports[0].location, 'passed': False}
    connection = None
    try:
        try:
            connection, descriptor, identity = identify(ports[0].device, args.previous_serial, uid)
        except RuntimeError:
            connection, descriptor, identity = identify(ports[0].device, target, uid)
        with connection:
            if descriptor.location != baseline['usb_location']:
                raise RuntimeError('USB location changed during verification')
            def query(command):
                connection.write((command+'\n').encode('ascii'))
                reply = connection.readline().decode('ascii').strip()
                if not reply:
                    raise RuntimeError(f'Missing service reply to {command}')
                return reply
            def no_errors():
                answer = query('SYST:ERR?')
                if parse_error(answer)[0]:raise RuntimeError(f'Service error: {answer}')
            if query('SERV:TYPE?') != SERVICE:
                raise RuntimeError('The separate identity migration service image is required')
            no_errors()
            before = [decode_record(query(f'SERV:PAGE? {i}'), allow_legacy=True) for i in range(2)]
            report['before_records'] = before
            # Save exact coefficient bytes before attempting the flash transaction.
            (args.output/'before-records.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
            old_fields = identity.split(',')
            expected = ','.join(old_fields[:2]+[target,old_fields[3]])
            if (active_record(before)['serial_word'] & ~0x40000000) not in (int(args.previous_serial), int(target)|0x80000000):
                raise RuntimeError('Stored identity differs from approved mapping')
            connection.write(b'SERV:MIGRATE\n')
            if query('*IDN?') != expected:raise RuntimeError('Migrated identity readback failed')
            no_errors()
            if query('SYST:SER:LOCK?') != '1':raise RuntimeError('Migration left identity unlocked')
            after = [decode_record(query(f'SERV:PAGE? {i}')) for i in range(2)]
            verify_migrated(before, after, target)
            # Retry is allowed only to repair the same mapping; completed copies
            # must not be rewritten when the service command is repeated.
            connection.write(b'SERV:MIGRATE\n')
            if query('*IDN?') != expected:raise RuntimeError('Retry changed identity')
            no_errors()
            retry = [decode_record(query(f'SERV:PAGE? {i}')) for i in range(2)]
            if retry != after:raise RuntimeError('Completed migration was not idempotent')
            connection.write(b'*RST\n')
            if query('*IDN?') != expected or query('SYST:SER:LOCK?') != '1':
                raise RuntimeError('Identity/lock did not survive settings reload')
            if query('CAL? 0') != baseline['queries']['CAL? 0'] or query('INSTR:RS485?') != baseline['queries']['INSTR:RS485?']:
                raise RuntimeError('Original calibration/address readback changed')
            no_errors()
            report.update(after_records=after, final_identity=expected, locked=True,
                          calibration_hardware_address_preserved_byte_for_byte=True, passed=True,
                          normal_firmware_restore_required=True)
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (args.output/'summary.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in report.items() if 'records' not in k},indent=2),flush=True)


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--previous-serial', choices=MAPPING, required=True)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    run(parser.parse_args())
