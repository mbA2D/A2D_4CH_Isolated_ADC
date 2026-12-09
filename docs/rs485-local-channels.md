# V5.1.0 development: local RS485 channels, global USB channels

V5.1.0 removes redundant global channel numbers from addressed RS485 commands.
The frame destination selects the board, and the SCPI channel selects one of
its four physical inputs. The USB gateway retains the existing chain numbering.
This is the historical V5.1.0 development checkpoint after V5.0.1.
V5.2.0 shifts board addresses to1–32; see [current addressing](one-based-addresses.md).

## Addressing contract

| Access | Request for address 1, input 1 | Reply example |
| --- | --- | --- |
| USB directly to that board | `MEAS:VOLT? 1` | `1.2345` |
| USB through address 0 gateway | `MEAS:VOLT? 5` | `1.2345` |
| Direct RS485 | `1 123 MEAS:VOLT? 1` | `1 123 1.2345` |

USB gateway channels 1–4 remain local. Channels 5–8 select address 1, channels 9–12
select address 2, and channels 125–128 select address 31. The gateway translates
only the channel argument; other arguments, including calibration real-number
representations and whitespace, are preserved. It adds the destination and its
durable request ID, then removes that envelope from a matching query reply.

RS485 channel arguments are local 1–4 at every destination. Values 5–128 are
rejected with error -222 on the addressed board. Channel 0 selects that board's
four local inputs for group reads, configuration setters and calibration
reset/save. Two-point calibration still requires a single input 1–4. There is
no broadcast operation. USB channel 0 likewise remains local to the USB board.

USB-connected nonzero-address boards retain their local aliases 1–4 and their
own global-channel aliases; they do not forward to other boards. Commands
without channel arguments still act on their receiving board. Explicit remote
access for arbitrary board-level commands is separate deferred work.

## Compatibility and implementation

Update every gateway and peer together: V5.0.1 sends/expects global channels on
RS485, while V5.1.0 sends/expects local ones. Direct RS485 clients must change
their channel arguments. USB host channel commands retain their existing meaning.
RS485 remains 230400 baud, 8N1. The V5 settings journal, calibration coefficients,
serial identity, USB update path, request IDs, error queue and command names are
retained. No CRC, write acknowledgements or additional SCPI commands were added.

The device parser validates RS485 channels against 0–4, keeps the original USB
global number for routing, and prepares an owned command payload with its
channel replaced by one digit. This replacement cannot grow the command. The
dispatcher uses the existing measurement/configuration/calibration functions
for channel 0 on either interface. The reusable SCPI library has no changes.

## Validation

Native regressions pass all 1,488 combinations of 31 remote destinations, four
inputs and twelve channel-based command families. They verify the actual
outbound frames, leading-zero/plus-sign channel arguments and frame-length
boundaries, while preserving calibration exponent/hexadecimal spellings and
whitespace in other arguments.
All 32 destinations accept local 1–4 on addressed RS485 and reject global
arguments without mutating board state; USB local/global aliases remain valid.
Group reads and calibration reset/save are exercised in the native harness.
All 52 application groups, the remaining native suites and 36 Python tests pass.

The 43,268-byte common ARM image has SHA256
`873df9f6adb8c1de4857b21d53b231ef3c6c95cc782a6727aff24de27f384eef`.
Linker RAM including reserved heap/stack remains 8,696 bytes.

Both 0003 and 0001 accepted the image through their original hub connections.
The functional test reused each physical peer at addresses 1–31, covering every
USB global channel 5–128 in both master directions: 2,882 forwarded queries,
2,138 direct/remote comparisons and 496 additional exact setter-target checks.
It also exercised all gain/data-rate/mode values, address 31, reply ordering,
simultaneous USB work and missing-peer recovery. Original settings were restored.

The production candidate then passed 15 minutes at 230400 baud, split equally
between both master directions:

| Master | Peer | Active seconds | Forwarded queries |
| --- | --- | ---: | ---: |
| 0003 | 0001 | 450.032 | 99,106 |
| 0001 | 0003 | 450.025 | 93,609 |

All **192,715** stress queries passed, including
20,646 maximum-length forwarded payloads,
2,578 checked setters,
5,154 simultaneous USB/RS485 rounds,
6 observed USB backpressure recoveries,
4 actual USB port reopens and
60 frozen ADC/calibration comparisons.
Missing-peer recovery, pending cancellation, delayed replies, fragmented and
oversized USB input, address 31 and configuration canaries passed. Host-observed
query latency was 3.37 ms median and 13.504 ms maximum.

Both units remain on V5.1.0 with original live/stored address 0, gain 1, 15 SPS and
continuous mode on all inputs. Calibration and serial readbacks match the
pre-update snapshots; both error queues are empty. Stored calibration/address
were explicitly reloaded and checked with `*RST`, followed by restoration of
the original live settings. The source/image hashes did not change during the run.

The [machine-readable record](rs485-local-channels-validation-2026-11-23.json)
contains all counters, final snapshots, timings and source/image hashes.

Direct raw RS485 input,
invalid global arguments and RS485 channel 0 cases are verified by native tests;
the physical setup uses the USB gateway rather than an independent RS485 adapter.
There are two physical nodes on the approximately 50 cm terminated CAT5e pair,
not 31 simultaneous peers. Real ADC reads have no specified reference stimulus
and do not establish absolute accuracy or physical channel selection.

Detailed evidence is under
`../Validation/2026-11-23_RS485_Local_Channels/` relative to the repository.
