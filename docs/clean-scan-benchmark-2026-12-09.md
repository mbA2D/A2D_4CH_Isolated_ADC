# Clean eight-channel scan benchmark — 2026-12-09

Both development boards ran unchanged normal V5.7.0 through the existing USB hub.
Serial 2650002 was the gateway first, followed by 2650001. In each direction the
gateway used live address 1 and the peer address 2. Each mode/rate/read-style case
ran 300 scans: 24 cases, **7,200 complete scans and 57,600 calibrated values**.
There were no failed timed scans. The inputs were unconnected.

## Clean collection method

The faster read style sends one USB write containing five LF-terminated queries:

```scpi
MEAS:VOLT? 0
MEAS:VOLT? 5
MEAS:VOLT? 6
MEAS:VOLT? 7
MEAS:VOLT? 8
```

The first response contains all four gateway inputs; four scalar responses come
from the peer through RS485. A second style sends eight individual queries for
channels 1–8, allowing separate host receipt timestamps for all eight channels.
All requests are batched into one USB write; the gateway still serializes bus requests.
This benchmarks the current USB gateway, not direct external-RS485 control.

Continuous-mode timing starts immediately before the query-batch write and ends
when the host receives LF for the final value. Triggered timing starts before
writing `BROAD:TRIG`, includes the conversion allowance, and ends at that same
final reply. Setup, calibration/configuration checks, error queries, readiness
qualification and result validation are outside timed scans. Timed scans contain
no identity fences, mode checks, raw-value queries or duplicate verification reads.

Continuous results are latest completed values. Polling faster than the ADC rate
can return the same sample again. Triggered scans invalidate caches and collect
a fresh result from each input after the broadcast trigger.

## Results for five-query collection

Entries below show the range of the two gateway-direction medians. P99 and
maximum are the larger corresponding value observed in either direction.

| ADC rate | Continuous median | Continuous P99 / max | Triggered median | Triggered P99 / max |
| --- | --- | --- | --- | --- |
| 15 SPS | 11.37–11.47 ms | 11.58 / 11.89 ms | 76.91–78.64 ms | 79.24 / 79.38 ms |
| 60 SPS | 11.37–11.49 ms | 11.64 / 11.91 ms | 28.73–28.97 ms | 29.74 / 30.50 ms |
| 240 SPS | 11.37–11.48 ms | 11.57 / 11.62 ms | 17.43–17.67 ms | 18.12 / 18.27 ms |

The separate eight-query style had medians of approximately 11.84–11.97 ms
in continuous mode. Its triggered medians were 77.46–78.94 ms at 15 SPS,
29.09–29.65 ms at 60 SPS, and 17.87–17.91 ms at 240 SPS.

## Conversion allowance

Before clean triggered cases, separate diagnostic trials used early voltage queries
and an IDN fence to find a delay with 12 consecutive successful scans. A small
margin was then added. These probes are not part of the timed benchmark.

| Gateway | 15 SPS wait request | 60 SPS wait request | 240 SPS wait request |
| --- | --- | --- | --- |
| 2650002 | 65.000 ms | 16.750 ms | 5.500 ms |
| 2650001 | 66.667 ms | 17.250 ms | 5.500 ms |

These are host delays before starting the measurement query batch, not direct
measurements of ADC conversion duration. USB/I2C processing continues after the
batch is sent. Windows sleep variation is included in the reported total times;
actual wait and readout-only statistics are retained in the JSON/raw records.
The delay choices passed this bench setup; they are not timing guarantees for
every unit, temperature or host. No fixed firmware broadcast guard was added.

## Channel timing skew

**Measured: host delivery skew.** The maximum-minus-minimum full-reply receipt
time across eight channel values had these medians:

| Read style | Continuous | Broadcast-triggered | Largest observed spread, either mode |
| --- | --- | --- | --- |
| Local four-value group + four remote queries | 9.131–9.264 ms | 9.122–9.267 ms | 9.548 ms |
| Eight individual queries | 10.876–11.006 ms | 10.872–11.000 ms | 11.223 ms |

The grouped local four values share one reply timestamp. That does not establish
zero sampling skew between those ADCs. Windows/USB may coalesce replies, so these
timestamps indicate when complete data became visible to the host, not I2C edges
or ADC conversion instants. The [per-channel CSV](clean-scan-channel-delivery-2026-12-09.csv)
contains median, P99 and maximum channel delivery offsets for every case.

**Not measured: actual sampling-time skew or conversion-completion skew.**
Normal firmware returns no ADC timestamps, and the inputs have no shared changing
signal. Constant/floating readings do not identify which instant was measured.
The host-delivery spreads above cannot be substituted for measurement-time skew.
A common time-varying input or suitably instrumented timing test is required.

The implementation sends an I2C general-call conversion command to each board's
four ADCs. Microchip describes that command as starting conversions together on
that I2C bus, while continuous conversion uses each ADC's internal oscillator.
This architectural behavior does not establish measured alignment across boards.
See [Microchip MCP3425 datasheet, sections 5.1 and 5.4.2](https://ww1.microchip.com/downloads/en/DeviceDoc/22072B.pdf).

## Restoration and evidence

Both original addresses were restored to 1. All inputs are back to gain 1,
15 SPS and continuous mode. Serial/hardware identity, lock state and calibration
readback match the original baseline; both error queues are empty. There were no
firmware changes, resets or persistent settings writes. Normal image SHA-256:

`b3bed8a0d2d6d8b8af1a68cb0c84a62a9ecc96a9cffaabc65a75b32600064432`

The [full statistics record](clean-scan-validation-2026-12-09.json) contains all
24 cases and final settings. Full raw scan/probe records and baseline are in the
project sibling directory `Validation/2026-12-09_Clean_Eight_Channel_Benchmark`.
The reusable runner is `tools/scan_benchmark.py --scans 300 --output <directory>`.
Its finally block verifies/restores settings and records cleanup failures.
