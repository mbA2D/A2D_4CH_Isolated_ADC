"""Read-only FNB58 HID power logging. Requires the optional `hidapi` package.

Only measurement initialization/poll commands are sent; no charging-protocol,
voltage, firmware-update or output-switch commands are implemented.
Protocol reference: https://github.com/yeckel/OpenFNB58 (USB HID description).
"""
import argparse
import csv
from datetime import datetime, timezone
import hashlib
import json
import math
from pathlib import Path
import struct
import time


def crc8(data):
    value = 0x42
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = ((value << 1) ^ (0x39 if value & 0x80 else 0)) & 255
    return value


def command(code):
    if code not in (0x81, 0x82, 0x83):
        raise ValueError('Only measurement initialization and polling are allowed')
    data = bytes([code]) + bytes(61)
    return b'\x00\xaa' + data + bytes([crc8(data)])


def samples(packet):
    if len(packet) != 64 or packet[:2] != b'\xaa\x04' or crc8(packet[1:63]) != packet[63]:
        raise ValueError('Invalid FNB58 measurement packet')
    result = []
    for offset in range(2, 62, 15):
        voltage, current = struct.unpack_from('<II', packet, offset)
        temperature = struct.unpack_from('<H', packet, offset + 13)[0] / 10
        voltage /= 100000
        current /= 100000
        if not (0 <= voltage <= 30 and 0 <= current <= 10 and -20 <= temperature <= 150):
            raise ValueError('Implausible FNB58 sample')
        result.append((voltage, current, voltage * current, temperature))
    return result


class Statistics:
    def __init__(self):
        self.count = 0
        self.total = [0.] * 4
        self.squared = [0.] * 4
        self.low = [math.inf] * 4
        self.high = [-math.inf] * 4

    def add(self, values):
        self.count += 1
        for i, value in enumerate(values):
            self.total[i] += value
            self.squared[i] += value * value
            self.low[i] = min(self.low[i], value)
            self.high[i] = max(self.high[i], value)

    def report(self):
        result = {'meter_samples': self.count}
        for i, name in enumerate(('voltage_V', 'current_A', 'power_W', 'meter_temperature_C')):
            mean = self.total[i] / self.count
            result[name] = {'mean': mean, 'min': self.low[i], 'max': self.high[i],
                            'standard_deviation': math.sqrt(max(0, self.squared[i] / self.count - mean * mean))}
        return result


def run(args):
    import hid
    matches = [d for d in hid.enumerate(0x2e3c, 0x5558)
               if d['serial_number'] == args.usb_serial and d['interface_number'] == 3]
    if len(matches) != 1:
        raise RuntimeError('Expected exactly one matching FNB58 HID interface')
    args.output.mkdir(parents=True, exist_ok=True)
    connection = hid.device()
    connection.open_path(matches[0]['path'])
    states = {}
    counters = {'packets': 0, 'invalid_packets': 0, 'info_packets': 0}
    start = time.monotonic()
    next_poll = start
    next_record = start
    next_summary = start
    last_packet = start
    failure = None

    def summary():
        result = {'usb_serial': args.usb_serial, 'product': matches[0]['product_string'],
                  'script_sha256': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                  'elapsed_seconds': time.monotonic() - start, 'counters': counters,
                  'states': {name: value.report() for name, value in states.items()},
                  'error': failure,
                  'limitations': ['Meter accuracy is not calibrated against a reference here.',
                                 'Host timestamps do not establish transient/inrush timing.',
                                 'Temperature is the meter temperature, not the ADC board temperature.']}
        temporary = args.output / 'summary.tmp'
        temporary.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        temporary.replace(args.output / 'summary.json')

    try:
        for code in (0x81, 0x82, 0x82):
            if connection.write(command(code)) != 65:
                raise RuntimeError('Incomplete FNB58 HID write')
            time.sleep(.08)
        with (args.output / 'power.csv').open('w', newline='') as stream, (args.output / 'raw.jsonl').open('w') as raw:
            writer = csv.writer(stream)
            writer.writerow(('time_utc', 'elapsed_seconds', 'state', 'voltage_V', 'current_A', 'power_W', 'meter_temperature_C'))
            while args.seconds == 0 or time.monotonic() - start < args.seconds:
                now = time.monotonic()
                if args.stop_file and args.stop_file.exists():
                    break
                if now >= next_poll:
                    if connection.write(command(0x83)) != 65:
                        raise RuntimeError('Incomplete FNB58 poll')
                    next_poll = now + 1
                packet = bytes(connection.read(64, 100))
                if not packet:
                    if now - last_packet > 5:
                        raise RuntimeError('No FNB58 samples for five seconds')
                    continue
                if packet[:2] != b'\xaa\x04':
                    counters['info_packets'] += 1
                    if counters['info_packets'] <= 10:
                        raw.write(json.dumps({'elapsed_seconds': now - start, 'hex': packet.hex()}) + '\n')
                    continue
                try:
                    values = samples(packet)
                except ValueError:
                    counters['invalid_packets'] += 1
                    raw.write(json.dumps({'elapsed_seconds': now - start, 'invalid_hex': packet.hex()}) + '\n')
                    continue
                last_packet = now
                counters['packets'] += 1
                state = 'unspecified'
                if args.state_file:
                    try:
                        state = json.loads(args.state_file.read_text())['state']
                    except (OSError, ValueError, KeyError):
                        state = 'state_unavailable'
                statistics = states.setdefault(state, Statistics())
                for value in values:
                    statistics.add(value)
                if now >= next_record:
                    averaged = [sum(v[i] for v in values) / len(values) for i in range(4)]
                    writer.writerow((datetime.now(timezone.utc).isoformat(), round(now - start, 6), state, *averaged))
                    stream.flush()
                    raw.write(json.dumps({'elapsed_seconds': now - start, 'state': state, 'hex': packet.hex()}) + '\n')
                    raw.flush()
                    next_record = now + .1
                if now >= next_summary:
                    summary()
                    next_summary = now + 30
    except BaseException as error:
        failure = str(error)
        raise
    finally:
        connection.close()
        summary()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--usb-serial', required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--state-file', type=Path)
    parser.add_argument('--stop-file', type=Path)
    parser.add_argument('--seconds', type=float, default=0)
    run(parser.parse_args())
