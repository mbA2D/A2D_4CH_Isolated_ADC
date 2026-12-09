"""ADC command-start / conversion-ready skew with a separate diagnostic image.

Both clocks align to TIM2-captured UART LF stop-bit rising edges. A second
common marker estimates relative clock rate. These are digital timing bounds,
not analog aperture measurements. No external signals are needed.
"""
import argparse
from datetime import datetime,timezone
import json
from pathlib import Path
import statistics
import time
import traceback

from rs485_link_test import Test,close_units


def spread_bounds(intervals):
    if not intervals or any(lo>hi for lo,hi in intervals):raise ValueError('Invalid intervals')
    return {'lower_us':max(0,max(lo for lo,hi in intervals)-min(hi for lo,hi in intervals)),
            'upper_us':max(hi for lo,hi in intervals)-min(lo for lo,hi in intervals),
            'midpoint_estimate_us':max((lo+hi)/2 for lo,hi in intervals)-min((lo+hi)/2 for lo,hi in intervals)}


def align_intervals(intervals,own_mark,reference_mark,frequency):
    lo,hi=own_mark;reflo,refhi=reference_mark
    if not 0<lo<=hi or not 0<reflo<=refhi:raise ValueError('Invalid common-clock markers')
    factor_low=reflo/hi*1e6/frequency;factor_high=refhi/lo*1e6/frequency
    return [[a*factor_low,b*factor_high] for a,b in intervals]


def run(args):
    args.output.mkdir(parents=True,exist_ok=True)
    rig=Test(args.output,'V5.7.0');raw=(args.output/'captures.jsonl').open('w',encoding='utf-8')
    report={'started_utc':datetime.now(timezone.utc).isoformat(),'local_date':'2026-12-09','passed':False,
            'restored_runtime':False,'normal_firmware_restore_required':True,'cases':[],
            'metric':'I2C command start bounds and RDY conversion-completion bounds; not analog aperture',
            'clock_reference':'Hardware capture of final LF stop-bit rising edge, master TX PB10 / peer RX PB11; second marker scales relative clocks',
            'limits':['TX-to-RX propagation delay not independently calibrated','Absolute oscillator frequency accuracy not calibrated','Diagnostic polling perturbs firmware workload']}
    try:
        rig.open();report['before']={n:u['before'] for n,u in rig.units.items()}
        for n in rig.units:
            if rig.query(n,'DIAG:TYPE?')!='A2D_ADC_SKEW_DIAGNOSTIC_20261209_V2':raise RuntimeError('Wrong diagnostic image')
        for master,peer in (('2650002','2650001'),('2650001','2650002')):
            rig.command(peer,'INSTR:RS485:SET 2');rig.command(master,'INSTR:RS485:SET 1')
            for rate in (15,60,240):
                rig.command(master,f'BROAD:DR {rate},0')
                for n in (master,peer):
                    if rig.query(n,'INSTR:DR? 0')!=','.join([str(rate)]*4):raise RuntimeError('Rate mismatch')
                for mode in (0,1):
                    for fast in (0,1):
                        frames=8 if mode else 1
                        case={'gateway':master,'peer':peer,'rate_sps':rate,'mode':'continuous_start' if mode else 'broadcast_triggered',
                              'poll_hz':400000 if fast else 100000,'trials':[]}
                        report['cases'].append(case)
                        for trial in range(args.trials):
                            rig.command(master,'BROAD:MODE 0,0')
                            time.sleep(1.3/rate+.010)
                            # Drain the incidental one-shot result before mode1
                            # so its first RDY=0 must be the new continuous result.
                            for n in (master,peer):rig.query(n,'INSTR:MODE? 0')
                            rig.command(master,f'DIAG:ARM {mode},0,{frames},{fast}')
                            rig.command(peer,f'DIAG:ARM {mode},1,{frames},{fast}')
                            rig.units[master]['connection'].write(b'BROAD:MODE 1,0\n' if mode else b'BROAD:TRIG\n')
                            # Stay off USB/UART during conversion capture.
                            time.sleep(frames/rate*1.35+.030)
                            states={n:[int(v) for v in rig.query(n,'DIAG:STATE?').split(',')] for n in (master,peer)}
                            for n,state in states.items():
                                if len(state)!=10 or state[:4]!=[0,0,1,0]:raise RuntimeError(f'{n}: capture failed: {state}')
                            rig.command(master,'DIAG:MARK')
                            marks={n:[int(v) for v in rig.query(n,'DIAG:CLOCK?').split(',')] for n in (master,peer)}
                            records={}
                            for n in (master,peer):
                                starts=[[int(v) for v in rig.query(n,f'DIAG:START? {ch}').split(',')] for ch in range(1,5)]
                                ends=[[[int(v) for v in rig.query(n,f'DIAG:READY? {ch},{frame}').split(',')]
                                       for ch in range(1,5)] for frame in range(frames)]
                                for intervals in [starts]+ends:
                                    if any(len(x)!=2 or not 0<=x[0]<=x[1] for x in intervals):raise RuntimeError('Invalid timestamp interval')
                                freq=states[n][9]
                                # Reject pre-existing results or missed/repeated RDY indications.
                                for ch in range(4):
                                    first=((ends[0][ch][0]+ends[0][ch][1])-(starts[ch][0]+starts[ch][1]))/2/freq
                                    if not .65/rate<first<1.4/rate:raise RuntimeError(f'Unexpected first conversion time: {n} {first}')
                                    for frame in range(1,frames):
                                        period=((ends[frame][ch][0]+ends[frame][ch][1])-(ends[frame-1][ch][0]+ends[frame-1][ch][1]))/2/freq
                                        if not .60/rate<period<1.4/rate:raise RuntimeError(f'Missed/repeated conversion: {n} {period}')
                                # Clock-correct peer times onto the gateway nominal-microsecond scale.
                                aligned_start=align_intervals(starts,marks[n],marks[master],states[master][9]) if n!=master else [[a*1e6/freq,b*1e6/freq] for a,b in starts]
                                aligned_ends=[align_intervals(e,marks[n],marks[master],states[master][9]) if n!=master else [[a*1e6/freq,b*1e6/freq] for a,b in e] for e in ends]
                                records[n]={'state':states[n],'clock_mark':marks[n],'start_cycles':starts,'ready_cycles':ends,
                                            'start_us':aligned_start,'ready_us':aligned_ends}
                            all_starts=records[master]['start_us']+records[peer]['start_us']
                            all_ends=[records[master]['ready_us'][i]+records[peer]['ready_us'][i] for i in range(frames)]
                            row={'gateway':master,'rate_sps':rate,'mode':case['mode'],'poll_hz':case['poll_hz'],'trial':trial,
                                 'boards':records,'start_spread':spread_bounds(all_starts),
                                 'end_spreads':[spread_bounds(e) for e in all_ends]}
                            case['trials'].append({k:v for k,v in row.items() if k!='boards'})
                            raw.write(json.dumps(row)+'\n');raw.flush()
                            for n in (master,peer):rig.no_errors(n)
                        starts=[x['start_spread']['midpoint_estimate_us'] for x in case['trials']]
                        ends=[x['end_spreads'][-1]['midpoint_estimate_us'] for x in case['trials']]
                        print(f'PASS {master} {rate} SPS {case["mode"]} {case["poll_hz"]} Hz polling: {args.trials} trials; start midpoint spread {statistics.median(starts):.1f} us, last end spread {statistics.median(ends):.1f} us',flush=True)
            for n in (master,peer):rig.command(n,'DIAG:STOP')
            rig.restore_settings()
        report['passed']=True
    except BaseException as error:
        report.update(error=str(error),traceback=traceback.format_exc());raise
    finally:
        try:
            # Restore normal readable ADC/cache behavior for the standard uploader.
            for n in rig.units:
                rig.command(n,'DIAG:STOP');rig.command(n,'*RST')
            time.sleep(.15);rig.restore_settings();report['restored_runtime']=True
        except Exception as error:report.update(passed=False,restoration_error=str(error))
        raw.close();errors=close_units(rig.units,rig.trace)
        if errors:report.update(passed=False,cleanup_errors=errors)
        (args.output/'summary.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
        print(json.dumps({k:v for k,v in report.items() if k not in ('cases','before','traceback')},indent=2),flush=True)
    if not report['passed'] or not report['restored_runtime']:raise RuntimeError('Diagnostic test or runtime restoration failed')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--trials',type=int,default=10)
    p.add_argument('--output',type=Path,required=True);args=p.parse_args()
    if args.trials<1:p.error('Use at least one trial')
    run(args)
