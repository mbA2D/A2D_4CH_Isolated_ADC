# Temporary ADC timing diagnostic

Normal firmware explicitly disables this instrumentation. Its V5.7.0 binary
remains unchanged. Do not distribute the diagnostic as production firmware.

```powershell
./tools/build.ps1 -Preset adc-skew-diagnostic
```

Output: `build/adc-skew-diagnostic/firmware.bin`. Install separately on each
identified board with the normal uploader while RS485 traffic is idle. The IDN
version remains V5.7.0; `DIAG:TYPE?` must return
`A2D_ADC_SKEW_DIAGNOSTIC_20261209_V2` to identify this image.

| Private USB command | Meaning |
| --- | --- |
| `DIAG:ARM <mode>,<role>,<frames>,<fast>` | Mode 0=triggered/1=continuous startup; role 0=gateway TX/1=peer RX; frames 1–8 (triggered requires 1); fast 0=100 kHz/1=400 kHz polling |
| `DIAG:STATE?` | Armed,active,done,error,capture-flags,capture-age-us,anchor-width-cycles,max-poll-gap-cycles,polls,CPU-Hz |
| `DIAG:START? <ch>` | Start-write lower/upper cycle offsets for local channel 1–4 |
| `DIAG:READY? <ch>,<index>` | Completion lower/upper cycle offsets; conversion index 0–7 |
| `DIAG:MARK` | Gateway emits a common clock marker after capture |
| `DIAG:CLOCK?` | Second-marker lower/upper cycle interval relative to initial marker |
| `DIAG:STOP` | Stop/disarm capture and restore normal I2C speed |

Private commands are USB-only except the silent address-0 `DIAG:MARK` receiver
on diagnostic peers. It is absent from normal firmware. TIM2 passively captures
existing UART pins; TIM3 retains DE safety control. No extra wires are used.

Before arming, configure the rate, select single-shot mode, wait for its
incidental conversion and drain RDY through configuration queries. Arm both
boards, then send normal `BROAD:TRIG` or `BROAD:MODE 1,0` through the gateway.
Avoid communication during acquisition. Fetch status/records afterward and use
the second common marker to correct relative clock rates.

```powershell
./.venv/Scripts/python.exe tools/adc_skew_test.py --trials 20 --output <directory>
```

The tool uses the current serials/UIDs/hub paths from the link-test fixture.
It validates first-conversion and repeated-period bounds and covers both gateway
directions, rates, modes and polling speeds. Cleanup stops capture and reloads
ADC state so ordinary readback works after diagnostic reads consumed ready flags.

Finally reinstall `build/release/firmware.bin` on both boards and restore original
live settings from the pre-diagnostic baseline. Verify identity, calibration,
hardware, lock, errors and absence of diagnostic commands. The runner restores
runtime settings but does not automatically restore normal firmware. No
calibration/address SAVE commands are used.

See [measured results and limits](../../docs/adc-skew-diagnostic-2026-12-09.md).
This diagnostic and the separate identity-migration service cannot be enabled together.
