"""Two-board V5.7 broadcast qualification through verified USB hub paths.

Run after normal updates. The baseline identifies both devices by chip UID and
physical hub path. Changes are RAM-only; original ADC settings/addresses and
calibration/identity are verified in cleanup. No direct RS485 adapter is used.
"""
import argparse
from collections import Counter
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import statistics
import time
import traceback

import rs485_link_test as link


def values(text, count):
    result = [float(v) for v in text.split(',')]
    if len(result) != count or not all(map(math.isfinite, result)):
        raise RuntimeError(f'Invalid ADC result: {text!r}')
    return result


def run(args):
    args.output.mkdir(parents=True, exist_ok=True)
    baseline = json.loads(args.baseline.read_text(encoding='utf-8'))
    expected_uids = {'2650002': '4977386D3659', '2650001': '4976386E3659'}
    for number, uid in expected_uids.items():
        if baseline[number]['usb_serial'] != uid or not baseline[number]['usb_location']:
            raise RuntimeError('Baseline does not identify the intended development units')
    link.TARGETS = {n: (uid, baseline[n]['usb_location']) for n, uid in expected_uids.items()}
    test = link.Test(args.output, 'V5.7.0')
    report = {'started_utc': datetime.now(timezone.utc).isoformat(), 'version': 'V5.7.0',
              'passed': False, 'restored': False, 'checks': Counter(), 'directions': [],
              'scope': 'Two real boards through USB hub, alternating USB gateway; inputs unconnected; no accuracy reference',
              'synchronization_spread': 'Not measured; USB timings do not measure ADC sampling alignment'}
    started = time.monotonic()
    try:
        test.open()
        report['before'] = {n: u['before'] for n, u in test.units.items()}
        for number in test.units:
            if test.query(number, 'SYST:SER:LOCK?') != '1':
                raise RuntimeError('Assigned legacy identity did not migrate locked')
            if test.query(number, 'CAL? 0') != baseline[number]['queries']['CAL? 0']:
                raise RuntimeError('Calibration differs from pre-upload baseline')
        for master, peer in (('2650002', '2650001'), ('2650001', '2650002')):
            test.command(peer, 'INSTR:RS485:SET 2')
            test.command(master, 'INSTR:RS485:SET 1')
            phase = {'gateway': master, 'peer': peer, 'trigger_dispatch_ms': [], 'rates': [], 'samples': []}
            report['directions'].append(phase)

            def broadcast(name, value, channel=0):
                old = {n: test.query(n, f'INSTR:{name}? 0').split(',') for n in (master, peer)}
                wanted = {n: [str(value) if channel == 0 or i + 1 == channel else v
                              for i, v in enumerate(old[n])] for n in old}
                begin = time.monotonic()
                test.units[master]['connection'].write(f'BROAD:{name} {value},{channel}\nINSTR:{name}? 5\n'.encode('ascii'))
                if test.receive(master) != wanted[peer][0]:
                    raise RuntimeError('Immediate unicast after broadcast returned wrong value')
                elapsed = (time.monotonic() - begin) * 1000
                for n in old:
                    if test.query(n, f'INSTR:{name}? 0').split(',') != wanted[n]:
                        raise RuntimeError('Broadcast did not update exactly the selected inputs')
                test.no_errors(master);test.no_errors(peer)
                report['checks']['broadcast_configuration'] += 1
                return elapsed

            config_latencies = []
            for name, options in (('GAIN', (1, 2, 4, 8)), ('DR', (15, 60, 240)), ('MODE', (0, 1))):
                for channel in range(5):
                    for value in options:
                        config_latencies.append(broadcast(name, value, channel))
            phase['configuration_then_remote_query_ms'] = {'median': statistics.median(config_latencies), 'maximum': max(config_latencies)}
            print(f'PASS {master}->{peer}: 45 broadcast configuration checks, all/individual inputs', flush=True)

            # Invalid USB wrappers must not transmit or mutate either board.
            for command, error in (('BROAD:GAIN 8,5', -222), ('BROAD:DR 100,0', -224), ('BROAD:TRIG?', -113)):
                old = {n: test.query(n, 'INSTR:GAIN? 0') for n in (master, peer)}
                test.units[master]['connection'].write((command + '\n*IDN?\nSYST:ERR?\n').encode('ascii'))
                if test.receive(master) != test.units[master]['before']['identity']:
                    raise RuntimeError('Unexpected setter output')
                if link.parse_error(test.receive(master))[0] != error:
                    raise RuntimeError('Invalid broadcast did not report expected local error')
                for n in old:
                    if test.query(n, 'INSTR:GAIN? 0') != old[n]:
                        raise RuntimeError('Invalid broadcast changed gain')
                test.no_errors(master);test.no_errors(peer)
                report['checks']['invalid_broadcast_rejected'] += 1

            broadcast('GAIN', 1)
            broadcast('MODE', 1)
            test.command(master, '*TRG')
            if test.query(master, 'INSTR:MODE? 0') != '0,0,0,0' or test.query(peer, 'INSTR:MODE? 0') != '1,1,1,1':
                raise RuntimeError('Ordinary USB trigger propagated unexpectedly')
            report['checks']['ordinary_usb_trigger_stays_local'] += 1

            # An immediate USB read can be not-ready: use an IDN fence rather
            # than a read timeout, then inspect the explicitly queried error.
            broadcast('DR', 15)
            c = test.units[master]['connection']
            c.write(b'BROAD:TRIG\nMEAS:VOLT? 0\n*IDN?\nSYST:ERR?\n')
            first = test.receive(master)
            if first == test.units[master]['before']['identity']:
                if link.parse_error(test.receive(master))[0] != 1001:
                    raise RuntimeError('Expected not-ready diagnostic')
                report['checks']['early_read_not_ready'] += 1
            else:
                values(first, 4)
                if test.receive(master) != test.units[master]['before']['identity'] or link.parse_error(test.receive(master))[0]:
                    raise RuntimeError('Early completed sample/fence failed')
                report['checks']['early_read_already_ready'] += 1

            for rate, settle in ((15, .090), (60, .030), (240, .012)):
                broadcast('DR', rate)
                rate_samples = []
                for index in range(args.cycles):
                    begin = time.monotonic()
                    c.write(b'BROAD:TRIG\nINSTR:MODE? 5\n')
                    if test.receive(master) != '0':
                        raise RuntimeError('Remote trigger failed to select single shot')
                    phase['trigger_dispatch_ms'].append((time.monotonic() - begin) * 1000)
                    # This test waits for ADC conversion, not a firmware bus guard.
                    time.sleep(max(0, settle - (time.monotonic() - begin)))
                    local = values(test.query(master, 'MEAS:VOLT? 0'), 4)
                    remote = [values(test.query(master, f'MEAS:VOLT? {ch}'), 1)[0] for ch in range(5, 9)]
                    # Single-shot cached data must match every direct USB read exactly.
                    direct = values(test.query(peer, 'MEAS:VOLT? 0'), 4)
                    if remote != direct:
                        raise RuntimeError('Forwarded result differs from same single-shot cached sample')
                    raw = {n: values(test.query(n, 'MEAS:VOLT:ADC? 0'), 4) for n in (master, peer)}
                    row = {'rate_sps': rate, 'index': index, 'gateway_volts': local, 'peer_volts': remote,
                           'raw_volts': raw, 'group_round_trip_ms': (time.monotonic() - begin) * 1000}
                    phase['samples'].append(row);rate_samples.append(row['group_round_trip_ms'])
                    report['checks']['broadcast_acquisitions'] += 1
                    report['checks']['real_channel_samples'] += 8
                    report['checks']['raw_channel_samples'] += 8
                    if index % 25 == 0:
                        test.no_errors(master);test.no_errors(peer)
                phase['rates'].append({'rate_sps': rate, 'cycles': args.cycles,
                                       'group_round_trip_ms': {'median': statistics.median(rate_samples), 'maximum': max(rate_samples)}})
                print(f'PASS {master}->{peer}: {args.cycles} broadcast acquisitions at {rate} SPS, eight real ADC inputs', flush=True)
            phase['trigger_dispatch_summary_ms'] = {'median': statistics.median(phase['trigger_dispatch_ms']),
                                                    'maximum': max(phase['trigger_dispatch_ms'])}
            test.no_errors(master);test.no_errors(peer)
            test.restore_settings()
        report['passed'] = True
    except BaseException as error:
        report.update(error=str(error), traceback=traceback.format_exc())
        raise
    finally:
        try:
            test.restore_settings()
            report['after'] = {}
            for n in test.units:
                state = {q: test.query(n, q) for q in ('*IDN?', 'INSTR:RS485?', 'CAL? 0', 'INSTR:GAIN? 0', 'INSTR:DR? 0', 'INSTR:MODE? 0', 'SYST:SER:LOCK?', 'SYST:ERR?')}
                if state['INSTR:RS485?'] != baseline[n]['queries']['INSTR:RS485?'] or state['CAL? 0'] != baseline[n]['queries']['CAL? 0']:
                    raise RuntimeError('Original address/calibration not restored')
                for name in ('GAIN', 'DR', 'MODE'):
                    if state[f'INSTR:{name}? 0'].split(',') != baseline[n]['configuration'][name]:
                        raise RuntimeError('Original configuration not restored')
                report['after'][n] = state
            report['restored'] = True
        except Exception as error:
            report.update(passed=False, restoration_error=str(error))
        cleanup = link.close_units(test.units, test.trace)
        if cleanup:report.update(passed=False, cleanup_errors=cleanup)
        report['seconds'] = time.monotonic() - started
        (args.output/'summary.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
        print(json.dumps({k:v for k,v in report.items() if k not in ('before','after','directions','traceback')}, indent=2), flush=True)
    if not report['passed'] or not report['restored']:
        raise RuntimeError('Qualification/restoration failed; inspect summary.json')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cycles', type=int, default=100)
    args = parser.parse_args()
    if args.cycles < 1:parser.error('Use at least one cycle per rate and direction')
    run(args)
