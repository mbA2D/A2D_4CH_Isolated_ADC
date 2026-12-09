# One-based board addresses — V5.2.0 development

Board addresses are now **1–32**. Address 1 is the USB gateway and the factory
default. RS485 commands use local channels 1–4 on the addressed board; USB keeps
one continuous channel range across the bus.
The board address is independent of its serial number.

| Board address | USB channels | RS485 payload channels |
| --- | --- | --- |
| 1 | 1–4 | 1–4 |
| 2 | 5–8 | 1–4 |
| 3 | 9–12 | 1–4 |
| 32 | 125–128 | 1–4 |

The USB channel is `4 * (address - 1) + local_channel`. For example,
`MEAS:VOLT? 5` sent to the USB gateway becomes `2 <request-id> MEAS:VOLT? 1`
on RS485. Address 0 is invalid; channel 0 still means the supported group of
four local inputs. It is not a bus broadcast. Only one master may drive the bus.

## Saved settings transition

On the first V5.2.0 boot, a valid older journal's saved address is increased by
one: 0 becomes 1, 1 becomes 2, and 31 becomes 32. This retains the same USB
channel groups. Calibration, serial identity and request-ID history are retained.
The journal uses its existing two flash pages and 60-byte record layout, with a
new format marker. Subsequent boots, settings reloads and updates recognize that
marker and do not increment the address again.

The write uses the existing journal commit and verification path. Interrupted
writes can recover from the other record. The host uploader checks the expected
shift against the saved pre-update settings, reloads the saved post-update record,
and checks calibration readback. Older firmware cannot read the new marker; the
new uploader blocks a downgrade below V5.2.0 before resetting the board.

Stop RS485 traffic during the transition and update all peers and gateways before
resuming it. Update host scripts that set or address boards using the old
zero-based values. USB channel numbers themselves retain their existing meaning.
The preceding V5.1.0 local-channel checkpoint is documented in
[its historical record](rs485-local-channels.md). Released V5.0.1 is unchanged.

## Validation

Native tests cover every old address, both page fallbacks, interrupted migration
writes at each flash operation, repeat loads, invalid new addresses, calibration,
serial identity and request-ID preservation. All native suites and 39 Python
tests passed. The common C/HAL image uses 43,396 bytes of flash and 8,696 bytes
of RAM including the configured reserve.

Both units, serials **0003** and **0001**, were upgraded through their original
shared USB hub. Their saved addresses changed from 0 to 1; serial identities
and calibration readback were retained. Invalid address setters 0 and 33 were
rejected without changing the live address. Repeating the same-image upload on
each board retained saved address 1, including after a settings reload.

The physical link used approximately 50 cm of CAT5e pair, termination enabled
at both ends, and 230400 baud. Only one board acted as master at a time.

- The routing matrix passed with both master roles: all 31 remote addresses,
  all 124 remote USB channels, 2,882 forwarded queries, 2,138 direct/forwarded
  comparisons and 496 additional checks of exact remote setter targets.
- The 15-minute stress run passed with **195,765 forwarded queries**:
  100,680 with 0003 as master and 95,085 with 0001 as master. Both directions
  exceeded one 65,536-ID reservation block and ran for at least 450 seconds.
- Stress coverage included 20,971 maximum-length payloads, 2,620 checked remote
  setters, 60 frozen direct/calibrated measurement comparisons, USB backpressure,
  missing peers, delayed replies, session cancellation, oversized and fragmented
  input, actual COM-port reopens and address 32. No failure was detected.
- Both directions passed another communication test after the repeat uploads.
  Final stored/live settings matched the original baselines with the intended
  address shift. Both units were left at address 1, gain 1, 15 SPS, continuous
  conversion, and empty error queues. Assign distinct addresses before normal
  shared-bus polling.

This is a two-board functional qualification. Unconnected input readings verify
data flow and consistency, not absolute voltage accuracy. Raw RS485 frame/group
tests and interrupted flash writes use native fakes; physical power cuts and a
32-board electrical installation were not tested.

The common candidate BIN is 43,396 bytes with SHA-256
`e291e273a76347a303d06cbf46c8a65730363505feff4dcd04d593840f7db238`.
The [machine-readable validation record](one-based-addresses-validation-2026-11-23.json)
contains snapshots, counts, upload receipts and evidence locations. Source/tool
hashes were checked against those frozen before hardware stress. These changes
remain local on `rs485-local-channels`; V5.2.0 has not been published as a release.
