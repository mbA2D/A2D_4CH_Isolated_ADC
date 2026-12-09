> V5.7.0 adds [silent address-0 broadcasts and USB gateway commands](manual.md#broadcast-trigger-and-configuration).
> They have no fixed post-broadcast guard. The unicast timing/recovery design
> and historical qualification below remain unchanged.

# V5.3.0: ID-free RS485 and immediate measurements

One controller uses USB or RS485, never both concurrently. Each valid addressed
RS485 request gets one completion response: address plus OK, OK plus query data,
or ERR plus the current error code and message. Setters acknowledge after
execution; query data is its own acknowledgement. USB setters remain silent.
Addresses 1–32, USB channels 1–128 and local RS485 channels 1–4/0 are retained.

## Timing architecture

Each RS485 line latches the conservative UART receive-batch timestamp containing
its first byte, including when that byte is prefetched behind another line.
Later fragments cannot refresh the timestamp. This is a conservative receive
time, not an exact hardware timestamp of the serial edge. The reply window starts
before execution. TIM3_CH4 directly controls PB1 transmit-enable in one-pulse
PWM mode and automatically shuts it off before 300 ms, even with interrupts
masked or the CPU stalled by flash. Wire time and a timing margin are reserved.
Resetting ADC/settings does not restart the window. Expired replies are
suppressed and queue 1104. Cycle-counter elapsed time includes stalls that
SysTick cannot fully account for.

The controller waits 400 ms for a complete response. Timeout/cancellation retains
the old window and requires 100 ms continuous quiet before another transaction.
NUL followed by LF discards incomplete requests. Startup uses the same guard.
Premature USB forwarding queues 1103. There are no ID counters or ID flash writes.

The bound prevents late transmission; absent or faulty hardware cannot be
guaranteed to acknowledge. A timed-out write has an unknown outcome: verify
state after recovery rather than automatically repeating it.

The first-byte timestamp is checked when LF completes the line. Incomplete-line
expiry has not been added: unfinished input and NUL/LF recovery retain their
existing behavior. Timestamp tracking stays in the ADC transport adapter; the
reusable SCPI parser has no clock or hardware dependency.

## Acquisition

Read commands never trigger or wait. Single-shot mode uses *TRG, then reads
after completion. Configuration can start an incidental hardware conversion;
single-shot reads discard it until explicit *TRG. `*TRG` starts all four ADCs together using general call.
Continuous mode starts when configured; reads return the latest completed
sample. Per-input caches are invalidated by configuration and triggers.
Without a valid completed sample, a read reports 1001. Group output is atomic.

For USB single-shot clients, allow the configured conversion interval before
reading: failed USB queries remain silent and queue an error. Direct RS485
clients receive an immediate ERR and may poll again after that response.

Flash saves remain one command; the RS485 completion ACK follows verification,
or ERR reports failure. No background save/status protocol is introduced.

## Controller and qualification

tools/rs485_client.py supplies 400 ms timeouts, recovery and no automatic retries.
Its request(address, command) returns query text, or None after a setter ACK.

Native tests cover completion framing, stale buffers, counter-free forwarding,
atomic errors, nonblocking measurements and hardware timer behavior. Temporary
diagnostic images additionally test physical GPIO cutoff, masked interrupts,
flash stalls, queued expired requests and real ADC conversions on both units.
Test hooks are absent from the normal image.

Evidence: ../Validation/2026-11-24_ID_Free_RS485. Two physical boards can prove
transaction capacity and routing but cannot qualify 32-board electrical loading.
The target is at least 128 real channel samples per second; simulated scan
capacity must not be presented as a 32-board physical qualification.

The wider/date-based serial format remains a separate proposed change.
Current persistent serial identities and calibration remain preserved.

## Results on 2026-11-24

Both units 0003 and 0001 passed through the original USB hub, with a roughly
50 cm CAT5e pair and termination at both ends. Hardware-qualified normal image
before the first-byte timestamp follow-up: 44,716 bytes,
SHA-256 `ef155a7d227f11fa9cf135f0690b6a22ce029de8d4b05fa212d68d9f66d282ce`.

| Check | Result |
| --- | --- |
| Routing, both master directions | All 31 remote addresses and USB channels 5-128; 2,882 forwarded queries and 496 address-matrix setter checks |
| Successful forwarded queries | 2.562 ms median; 3.529 ms maximum |
| 128-read equivalent scan, 0003 gateway | 100 scans; 338.825 ms median, 370.661 ms maximum |
| 128-read equivalent scan, 0001 gateway | 100 scans; 335.080 ms median, 343.574 ms maximum |
| Hardware DE cutoff with interrupts masked | PB1 pin readback fell at 298 ms on both units during 350/500 ms stalls |
| Flash stall crossing deadline | Timer expired and DE went low; no late response; saved address restored |
| Fresh four-ADC single-shot acquisition | 180 groups across 15/60/240 SPS; 75.329 ms worst at 15 SPS, including host polling |
| All ADCs not ready | Explicit error in under 4.8 ms host round trip |
| Portable/native and Python checks | All passed; 50 Python tests |

The 128-read scan repeats one remote board's four inputs 31 times. Its worst
observed period corresponds to 2.698 scans/second and gives transaction-rate
headroom for the 1 Hz goal. Qualification with 32 physical boards remains open.
Inputs were unconnected, so this verifies real acquisition and communication,
not absolute voltage accuracy. The 300 ms contract remains unchanged.

Configuration reads now retain completed samples in the same measurement cache:
ADC readback consumes the new-result flag and must not discard that sample.
Hardware checks verified this in continuous and triggered single-shot modes,
including 20 identical repeat reads of each completed single shot.

Temporary diagnostic V5.3.1 images exercised fault injection using the production
deadline/transport code. Both units were then flashed back to the normal V5.3.0
image, with original serials, calibration, saved/live address 1, gain 1, 15 SPS,
continuous mode and empty error queues verified. No diagnostic hooks remain.
Distinct addresses must be assigned before ordinary two-board bus polling.

See the [machine-readable validation record](id-free-rs485-validation-2026-11-24.json)
for image receipts, source hashes, readings, individual probes and limitations.
Changes are uncommitted and unpublished; V5.0.1 remains the published release.

### First-byte timestamp follow-up

Four added regression groups cover fragmented requests retaining their first
timestamp, expired fragmented setters not executing, prefetched partial lines
and resynchronization, and clock wrap. The first regression failed against the
previous implementation and passes with the timestamp latch. All native suites
pass (63 application groups), all 50 Python tests pass, and the STM32 build passes.
The new image was 44,868 bytes; at this checkpoint the follow-up had not yet been
flashed to either unit. It was subsequently tested on both boards, including
fragmented requests and expired setters, during the
[V5.4.0 qualification](V5.4.0-qualification-2026-11-25.md).
The earlier hardware record above applies to its frozen image. No partial-line
cleanup, framing/recovery change or watchdog implementation is included.
