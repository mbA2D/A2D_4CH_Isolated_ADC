# ADC start and completion skew — 2026-12-09

A separate diagnostic build measured both boards through the existing USB hub
and RS485 bus. Inputs were unconnected; no external timing equipment was used.
Both boards are restored to unchanged normal V5.7.0.

These are **I2C start-command bounds and ADC RDY completion bounds**. They are
not USB reply-arrival timing and do not measure exact internal analog aperture.

## Results across eight ADCs

Each row combines 20 trials in each gateway direction with 400 kHz diagnostic
status polling. Start writes remained at the normal 100 kHz I2C rate. Envelopes
include transaction, polling and clock-alignment uncertainty, subject to the
uncalibrated systematic limits below. They are observations, not product guarantees.

| ADC rate | Broadcast start-command skew | Broadcast completion skew |
| --- | --- | --- |
| 15 SPS | 0.000–0.330 ms | 5.846–6.821 ms |
| 60 SPS | 0.000–0.332 ms | 1.357–2.326 ms |
| 240 SPS | 0.000–0.332 ms | 0.126–1.173 ms |

The start-command intervals overlap, so a positive lower bound cannot be
resolved. Their midpoint estimate was about 0.133 ms; that is not an exact
measured offset. Each board's four ADCs receive a shared I2C general-call command.

| ADC rate | Continuous initial start-command skew | First completion skew | Eighth completion skew |
| --- | --- | --- | --- |
| 15 SPS | 1.719–2.127 ms | 6.855–7.961 ms | 52.520–53.350 ms |
| 60 SPS | 1.720–2.128 ms | 2.202–3.322 ms | 13.837–14.710 ms |
| 240 SPS | 1.721–2.126 ms | 1.582–2.870 ms | 3.997–4.818 ms |

Continuous mode starts through four sequential configuration writes per board.
The eighth-result comparison matches conversion number eight after a known
startup; it is not the sample-age difference for every arbitrary continuous read.
Eventually different ADCs can be on different conversion numbers. Only the
initial start command is timestamped; subsequent internal starts are not exposed.

## Interpretation

At nominal 15 SPS, median per-channel period estimates over eight conversions
ranged from approximately **58.2 to 64.7 ms** across these ADCs. The differing
periods explain accumulating continuous-mode drift. Broadcast triggering keeps
starts close but does not make conversion durations identical.

This is consistent with independent internal ADC oscillators. Microchip specifies
11–20.5 SPS for nominal 15 SPS, 44–82 SPS for nominal 60 SPS, and 176–328 SPS for
nominal 240 SPS under the datasheet's electrical conditions. Those component
limits are not product bench guarantees. See the
[MCP3425 electrical characteristics and sections 5.1/5.4.2](https://ww1.microchip.com/downloads/en/DeviceDoc/22072B.pdf).

## Method and uncertainty

1. TIM2 captures rising edges on existing UART TX PB10 and RX PB11 pins without
   changing their GPIO modes. The final LF byte's stop-bit leading edge is the
   common reference. Hardware capture avoids interrupt/USB-arrival timing.
2. DWT cycle counts bracket each I2C write. The entire transaction bounds command
   delivery, rather than directly observing the internal ADC's start instant.
3. Last-busy and first-ready read transactions bound each ADC completion.
4. A second common UART marker after capture measures relative MCU clock rate.
   Peer intervals are scaled onto the gateway clock with uncertainty propagated.
5. For intervals [L_i,U_i], spread is bounded below by
   max(0,max(L_i)-min(U_i)) and above by max(U_i)-min(L_i). Midpoints are estimates.

The hardware-reference brackets were about 2.3–2.4 microseconds wide. At 400 kHz,
individual completion intervals were about 0.4–0.56 ms wide. The same experiment
also ran at 100 kHz to expose the wider polling uncertainty. Fast polling begins
only after start writes finish, and returns to 100 kHz on completion or stop.
No production bus-speed change was made. Mapping reference:
[ST RM0008, TIM2 alternate-function remapping](https://www.st.com/resource/en/reference_manual/rm0008-.pdf).

The 480 captures cover two gateway directions, three rates, two modes, two poll
speeds and 20 trials, yielding 17,280 conversion intervals. No USB query traffic
was sent during acquisition. Period checks reject repeated/missed ready flags.

Fixed TX/transceiver/RX propagation and absolute oscillator accuracy were not
independently calibrated. Cross-board envelopes retain those systematic limits;
they are not certified absolute timing limits. Diagnostic polling adds workload.
Precise analog aperture, temperature/supply extremes and 32-board timing were
not tested. A changing input signal would still be needed for analog phase tests.

## Restoration and evidence

Both boards run normal V5.7.0; `DIAG:TYPE?` is undefined. Original calibration,
hardware, serial, lock and ADC settings were verified. Both have address 1,
gain 1, 15 SPS, continuous mode and empty error queues. Normal image SHA-256:

`b3bed8a0d2d6d8b8af1a68cb0c84a62a9ecc96a9cffaabc65a75b32600064432`

See the [statistics/restoration record](adc-skew-validation-2026-12-09.json),
[per-channel CSV](adc-skew-channel-intervals-2026-12-09.csv), and
[diagnostic instructions](../diagnostic/adc_skew/README.md). Raw records are in
the project sibling directory `Validation/2026-12-09_ADC_Start_End_Skew/main`.
Native regressions and 79 Python tests passed, including interval-bound and
relative-clock scaling tests.
