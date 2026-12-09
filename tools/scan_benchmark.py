"""Clean eight-input USB-gateway benchmark on the two UID-verified boards.

No firmware changes or persistent writes. Timed scans contain only voltage
queries, with a broadcast trigger and empirically qualified conversion wait in
triggered mode. Setup/readiness probes and integrity checks are outside scans.
Host reply times measure delivery skew, not ADC sampling-time skew.
"""
import argparse
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import statistics
import time
import traceback

from rs485_link_test import Test, close_units
from scpi_errors import parse_error


def distribution(numbers):
    data=sorted(numbers)
    if not data:return None
    def percentile(fraction):
        position=(len(data)-1)*fraction;lo=int(position);hi=min(lo+1,len(data)-1)
        return data[lo]+(data[hi]-data[lo])*(position-lo)
    return {'count':len(data),'minimum':data[0],'median':statistics.median(data),
            'mean':statistics.mean(data),'p95':percentile(.95),'p99':percentile(.99),'maximum':data[-1]}


def payload_for(style):
    if style=='local_group':
        return b'MEAS:VOLT? 0\n'+b''.join(f'MEAS:VOLT? {c}\n'.encode() for c in range(5,9)),[4,1,1,1,1]
    return b''.join(f'MEAS:VOLT? {c}\n'.encode() for c in range(1,9)),[1]*8


def receive_lines(connection, count=None, *, fence=None):
    deadline=time.perf_counter()+2
    pending=bytearray();lines=[];arrivals=[]
    while time.perf_counter()<deadline:
        part=connection.read(max(1,connection.in_waiting))
        stamp=time.perf_counter_ns()
        if not part:continue
        pending.extend(part)
        while b'\n' in pending:
            line,_,rest=pending.partition(b'\n');pending[:]=rest
            text=line.removesuffix(b'\r').decode('ascii')
            if fence is not None and text==fence:
                if pending:raise RuntimeError('Unexpected data after fence')
                return lines,arrivals,stamp
            lines.append(text);arrivals.append(stamp)
            if count is not None and len(lines)==count:
                if pending:raise RuntimeError('Unexpected data after complete scan')
                return lines,arrivals,stamp
    raise TimeoutError(f'Incomplete measurement batch: {len(lines)} complete replies, partial={pending!r}')


def parse_scan(lines,counts):
    if len(lines)!=len(counts):raise RuntimeError('Wrong number of measurement replies')
    result=[]
    for line,count in zip(lines,counts):
        fields=line.split(',')
        if len(fields)!=count:raise RuntimeError(f'Wrong field count: {line!r}')
        data=[float(v) for v in fields]
        if not all(map(math.isfinite,data)):raise RuntimeError('Non-finite measurement')
        result.extend(data)
    return result


def run(args):
    args.output.mkdir(parents=True,exist_ok=True)
    rig=Test(args.output,'V5.7.0')
    report={'started_utc':datetime.now(timezone.utc).isoformat(),'local_date':'2026-12-09','passed':False,'restored':False,
            'firmware':'V5.7.0','scans_per_case':args.scans,'directions':[],
            'sampling_skew':{'measured':False,'reason':'No ADC timestamps or common input timing reference in production firmware'},
            'method':{'transport':'One USB gateway through existing hub, peer reached over 230400-baud RS485',
                      'timed_commands':'Only voltage queries; triggered mode prepends BROAD:TRIG and conversion allowance',
                      'checks':'Outside timed scans; numeric validation after final reply timestamp',
                      'continuous_semantics':'Latest values; scans faster than ADC conversion can repeat samples',
                      'delivery_skew':'Host LF-receipt spread, not sampling skew; local group shares one reply timestamp'}}
    raw=(args.output/'scans.jsonl').open('w',encoding='utf-8')
    probe=(args.output/'readiness-probes.jsonl').open('w',encoding='utf-8')
    try:
        rig.open();report['before']={n:u['before'] for n,u in rig.units.items()}
        (args.output/'before.json').write_text(json.dumps(report['before'],indent=2)+'\n',encoding='utf-8')
        for master,peer in (('2650002','2650001'),('2650001','2650002')):
            rig.command(peer,'INSTR:RS485:SET 2');rig.command(master,'INSTR:RS485:SET 1')
            c=rig.units[master]['connection'];c.timeout=.050
            identity=rig.units[master]['before']['identity']
            phase={'gateway':master,'peer':peer,'cases':[],'readiness_qualification':[]}
            report['directions'].append(phase)
            for rate in (15,60,240):
                rig.command(master,f'BROAD:DR {rate},0')
                for unit in (master,peer):
                    if rig.query(unit,'INSTR:DR? 0')!=','.join([str(rate)]*4):raise RuntimeError('Rate readback mismatch')
                rig.no_errors(peer)
                rig.command(master,'BROAD:MODE 1,0');time.sleep(2/rate+.01)
                for style in ('local_group','individual'):
                    measure_case(rig,master,peer,c,rate,'continuous',style,0,args.scans,phase,raw)
                # Qualification only: probe early reads with an IDN fence, so
                # missing USB query replies never become ambiguous timeouts.
                payload,counts=payload_for('local_group')
                nominal=1/rate
                candidate=nominal*.90
                step=max(.0005,nominal*.025)
                attempts=[]
                while True:
                    successes=0
                    for trial in range(12):
                        time.sleep(nominal*1.2+.003)
                        start=time.perf_counter_ns();c.write(b'BROAD:TRIG\n')
                        time.sleep(max(0,candidate-(time.perf_counter_ns()-start)/1e9))
                        sent=time.perf_counter_ns();c.write(payload+b'*IDN?\n')
                        lines,arrivals,_=receive_lines(c,fence=identity)
                        complete=len(lines)==len(counts)
                        errors=[]
                        for _ in range(9):
                            err=rig.query(master,'SYST:ERR?');code,_=parse_error(err)
                            if code==0:break
                            if code!=1001:raise RuntimeError(f'Unexpected readiness error: {err}')
                            errors.append(code)
                        else:raise RuntimeError('Readiness error queue failed to drain')
                        if complete:parse_scan(lines,counts);successes+=1
                        elif not errors:raise RuntimeError('Missing data without not-ready error')
                        row={'gateway':master,'rate':rate,'candidate_wait_ms':candidate*1000,'actual_wait_ms':(sent-start)/1e6,'complete':complete,'errors':errors}
                        probe.write(json.dumps(row)+'\n')
                        if not complete:break
                    attempts.append({'candidate_wait_ms':candidate*1000,'successes':successes})
                    if successes==12:break
                    candidate+=step
                    if candidate>nominal*1.5+.010:raise RuntimeError('Could not qualify conversion wait')
                # Add a small explicit scheduling/device margin; not a firmware guard.
                qualified=candidate+max(.00075,nominal*.025)
                phase['readiness_qualification'].append({'rate_sps':rate,'attempts':attempts,'selected_wait_ms':qualified*1000})
                print(f'PASS gateway {master}: readiness qualified at {rate} SPS; clean wait {qualified*1000:.3f} ms',flush=True)
                for style in ('local_group','individual'):
                    measure_case(rig,master,peer,c,rate,'broadcast_triggered',style,qualified,args.scans,phase,raw)
            rig.restore_settings()
        report['passed']=True
    except BaseException as error:
        report.update(error=str(error),traceback=traceback.format_exc())
        raise
    finally:
        try:
            rig.restore_settings();report['restored']=True
            report['after']={}
            for n,u in rig.units.items():
                after={q:rig.query(n,q) for q in ('*IDN?','INSTR:RS485?','CAL? 0','INSTR:GAIN? 0','INSTR:DR? 0','INSTR:MODE? 0','SYST:SER:LOCK?','SYST:ERR?')}
                if after['*IDN?']!=u['before']['identity'] or after['SYST:SER:LOCK?']!='1' or after['SYST:ERR?']!='0,"No error"':
                    raise RuntimeError('Final identity/lock/error state changed')
                report['after'][n]=after
        except Exception as error:report.update(passed=False,restored=False,restoration_error=str(error))
        raw.close();probe.close()
        errors=close_units(rig.units,rig.trace)
        if errors:report.update(passed=False,cleanup_errors=errors)
        (args.output/'summary.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
        print(json.dumps({'passed':report['passed'],'restored':report['restored'],'output':str(args.output)},indent=2),flush=True)
    if not report['passed'] or not report['restored']:raise RuntimeError('Benchmark or restoration failed')


def measure_case(rig,master,peer,c,rate,mode,style,wait,scans,phase,raw):
    payload,counts=payload_for(style)
    duration=[];readout=[];delivery=[];per_channel=[];actual_wait=[]
    # No extra device commands between timed scans; setup checks happen here.
    rig.no_errors(master);rig.no_errors(peer)
    for index in range(scans):
        start=time.perf_counter_ns()
        if mode=='broadcast_triggered':
            c.write(b'BROAD:TRIG\n');time.sleep(max(0,wait-(time.perf_counter_ns()-start)/1e9))
        sent=time.perf_counter_ns();c.write(payload)
        lines,arrivals,finish=receive_lines(c,len(counts))
        # Validation and recording are after the timed final LF receipt.
        volts=parse_scan(lines,counts)
        channel_times=[(stamp-start)/1e6 for stamp,count in zip(arrivals,counts) for _ in range(count)]
        total=(finish-start)/1e6;read=(finish-sent)/1e6;skew=channel_times[-1]-channel_times[0]
        duration.append(total);readout.append(read);delivery.append(skew);per_channel.append(channel_times)
        actual_wait.append((sent-start)/1e6)
        raw.write(json.dumps({'gateway':master,'mode':mode,'rate_sps':rate,'style':style,'index':index,
                              'total_ms':total,'readout_ms':read,'wait_ms':(sent-start)/1e6,
                              'channel_receipt_ms':channel_times,'volts':volts})+'\n')
    rig.no_errors(master);rig.no_errors(peer)
    case={'rate_sps':rate,'mode':mode,'style':style,'queries_per_scan':len(counts),'payload_bytes':len(payload),
          'requested_conversion_wait_ms':wait*1000,'total_ms':distribution(duration),'readout_ms':distribution(readout),
          'actual_wait_ms':distribution(actual_wait),'delivery_skew_ms':distribution(delivery),
          'channel_receipt_ms':[distribution([row[i] for row in per_channel]) for i in range(8)]}
    phase['cases'].append(case)
    print(f'PASS {master} {rate} SPS {mode} {style}: {scans} scans, median {statistics.median(duration):.3f} ms, p99 {case["total_ms"]["p99"]:.3f} ms; host delivery spread {statistics.median(delivery):.3f} ms',flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--scans',type=int,default=300);p.add_argument('--output',type=Path,required=True)
    args=p.parse_args()
    if args.scans<10:p.error('Use at least 10 scans per case')
    run(args)
