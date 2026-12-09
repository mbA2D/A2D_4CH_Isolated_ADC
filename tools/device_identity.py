"""Parse the four-field ADC identity, including legacy firmware-only revisions."""
import re
from datetime import date


def validate_serial(serial, *, allow_legacy=True):
    if isinstance(serial, str):
        if allow_legacy and re.fullmatch(r'[0-9]{4}', serial):
            return serial
        if re.fullmatch(r'[0-9]{7}', serial):
            year, week, sequence = int(serial[:2]) + 2000, int(serial[2:4]), int(serial[4:])
            try:
                date.fromisocalendar(year, week, 1)
            except ValueError:
                raise RuntimeError('Serial requires a valid ISO week for its year') from None
            if not 1 <= sequence <= 999:
                raise RuntimeError('Serial weekly sequence must be 001-999')
            return serial
    formats = 'four digits (legacy) or ' if allow_legacy else ''
    raise RuntimeError('Serial must contain ' + formats + 'seven digits YYWWNNN')


def revisions(identity):
    fields = identity.strip().split(',')
    if len(fields) != 4:
        raise RuntimeError('Expected four identity fields')
    if fields[2] != 'UNASSIGNED':
        validate_serial(fields[2])
    field = fields[3]
    if re.fullmatch(r'V[0-9]+\.[0-9]+\.[0-9]+', field):
        return field, None
    match = re.fullmatch(r'FW:(V[0-9]+\.[0-9]+\.[0-9]+) HW:([0-9]+\.[0-9]+|UNASSIGNED)', field)
    if not match:
        raise RuntimeError('Unrecognized firmware/hardware identity revision')
    hardware = match[2]
    if hardware != 'UNASSIGNED':
        major, minor = map(int, hardware.split('.'))
        if not 1 <= major <= 65535 or not 0 <= minor <= 65535 or hardware != f'{major}.{minor}':
            raise RuntimeError('Invalid hardware revision in identity')
    return match[1], hardware


def firmware_version(identity):
    return revisions(identity)[0]
