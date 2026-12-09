# A2D 4CH Isolated ADC — User and Programming Manual

**Firmware: V5.7.0 · Document updated: 2026-12-09**

This manual describes all 29 commands in the V5.7.0 firmware. Read `*IDN?` to
check the version installed on your device before using these examples. This
manual does not describe the older published V2.1.3 release.

The interface uses a limited SCPI-like command set with exact, case-sensitive
names. This document is the current programming reference. Older spec sheets
contain obsolete query syntax and calibration argument order.

## Contents

- [Getting started](#getting-started)
- [Command syntax and replies](#command-syntax-and-replies)
- [Channels and RS485 addressing](#channels-and-rs485-addressing)
- [Broadcast trigger and configuration](#broadcast-trigger-and-configuration)
- [Complete command list](#complete-command-list)
- [Identification, reset and trigger](#identification-reset-and-trigger)
- [Measurements and ADC settings](#measurements-and-adc-settings)
- [Calibration](#calibration)
- [Address, serial number and firmware updates](#address-serial-number-and-firmware-updates)
- [Errors](#errors)
- [Settings and persistence](#settings-and-persistence)
- [Python example](#python-example)
- [Troubleshooting and compatibility](#troubleshooting-and-compatibility)

## Getting started

Connect the device by USB and open its virtual COM port. Use 115200 baud,
8 data bits, no parity, one stop bit and no hardware flow control. USB CDC
stores the selected line settings without using them as a physical UART baud
rate. The separate RS485 UART runs at **230400 baud, 8N1**. All boards on the
bus must use the same baud rate and addressing format. V5.3.0 uses local
channels and ID-free completion replies on RS485; update every bus board together. V5.0.1 used global RS485
channels at the same baud rate, while V5.0.0 also used the older 57600 baud rate.

Assert **DTR** while communicating. Send ASCII commands terminated by LF
(`\n`); CRLF (`\r\n`) is also accepted. Start with a two-second host read
timeout. Close other programs that may have the port open.

Send these queries individually and read one reply after each:

```scpi
*IDN?
INSTR:RS485?
INSTR:GAIN? 0
MEAS:VOLT? 0
SYST:ERR?
```

Illustrative replies, in the same order:

```text
A2D Electronics,4CH Isolated ADC,2649001,FW:V5.7.0 HW:1.0
1
1,1,1,1
1.234500,2.345600,3.456700,4.567800
0,"No error"
```

The serial number and readings depend on the connected unit. Channel 0 readings
contain the four local inputs, in physical channel order. Unconnected inputs
are not voltage references and should not be used to establish accuracy.

## Command syntax and replies

- Command names must match the spelling and case shown here. Abbreviations,
  lowercase names and an optional leading colon are not supported.
- Put `?` at the end of the query **header**, before its parameters:
  `MEAS:VOLT? 1`. `MEAS:VOLT 1?` and `MEAS:VOLT 1` are invalid.
- Separate the header from parameters with whitespace. Separate multiple
  parameters with commas: `INSTR:GAIN 4,1`.
- Spaces and tabs around commas are allowed: `INSTR:GAIN 4 , 1`. Missing commas,
  repeated commas, empty fields and leading/trailing commas are invalid.
- Send **one command per line**. Any semicolon rejects the entire line, so
  `INSTR:GAIN 4,1;*IDN?` executes neither command. Separate LF-terminated lines
  may be transmitted together and are processed in order.
- Angle brackets in syntax descriptions mark required parameters; do not send
  the brackets. There are no optional parameters in the command list.
- Integer parameters use decimal digits, with an optional leading `+` except
  for the serial number. Negative values, fractions and hexadecimal integer
  notation are rejected. Calibration points accept finite real numbers,
  including decimal exponents such as `1.25e-3`. Use `.` as the decimal point
  and do not append unit suffixes. The real-number converter also accepts
  C-style hexadecimal floats; decimal notation is recommended for clients.
- A successful query returns one CRLF-terminated line. Lists use commas without
  spaces. Voltage replies have six decimal places; calibration coefficients
  have five; configuration replies are decimal integers. Displayed digits do
  not imply measurement accuracy.
- **USB setters and other non-query commands produce no reply**, including no `OK`.
  USB failures queue an error without a reply. Addressed RS485 commands instead
  return the completion envelope described below.
  Read only after a query. On a query timeout, retrieve the cause with
  `SYST:ERR?`; do not substitute zero for a missing measurement.
- Blank lines are ignored. A line may contain at most 199 bytes before LF,
  including an optional CR. Oversized lines and lines containing NUL are
  discarded through LF. Forwarded commands have a smaller payload limit
  because the RS485 envelope shares the 200-byte frame buffer; keep commands short.

The firmware does not implement compound commands, quoted input strings,
binary blocks, SCPI channel lists such as `(@1:4)`, or full SCPI/IEEE 488.2 status
reporting. Quoted descriptions in error **replies** are supported.

## Channels and RS485 addressing

Each board has four physical inputs and an address `A` from 1 to 32. Its USB global
channels are `4*(A-1)+1` through `4*A`:

| Board address | Global channels |
| --- | --- |
| 1 | 1–4 |
| 2 | 5–8 |
| 3 | 9–12 |
| 32 | 125–128 |

The software address space supports 32 boards including the master, or 128 input
channels. This is an addressing limit, not a qualification of every 32-board
physical installation. The hardware tests so far use two boards. Cable length,
topology, termination, electrical loading and baud rate must be qualified for
the intended installation.

Use one main bus cable with short connections to each board. Enable termination
only at the two physical ends of that cable; disable it on intermediate boards.
Use one master at a time. Idle peers do not add a protocol reply delay to a
query for another board, but polling all inputs takes longer as boards are added.
Each missing-peer command can add the 400 ms controller timeout.

Through USB, channels 1–4 always select that USB-connected board's physical
inputs. Its own global channel numbers also select those inputs. Channel 0
means the local group of four, not every board on the chain.

Only an address 1 board forwards USB channel commands to other boards. For
example, `MEAS:VOLT? 5` sent to that master queries address 2, physical input 1.
The gateway translates the channel before transmission: `2 MEAS:VOLT? 1`.
Likewise USB channel 9 becomes address 3/local 1, and channel 128 becomes address 32/local 4.
Other arguments retain their original spelling and precision.
A USB-connected board with an address other than 1 does not forward commands for
other boards. Ordinary commands without a channel parameter act on the board receiving them.
The explicit USB `BROAD:*` commands below propagate to the chain.

Direct RS485 access always uses **local channels 1–4**, regardless of board
address. The destination in the frame selects the board; the SCPI channel
selects its physical input. Global channel numbers 5–128 are rejected on RS485.
Channel 0 selects the four local inputs on that one addressed board, never a
broadcast to the bus.

| Command family | Channel 0 through USB | Channel 0 through addressed RS485 |
| --- | --- | --- |
| Voltage, raw-voltage and configuration queries | Four local values | Four local values |
| `CAL?` | Four offset/gain pairs | Four offset/gain pairs |
| `INSTR:GAIN`, `INSTR:DR`, `INSTR:MODE` | Set all four local inputs | Set all four local inputs |
| `CAL:RESET`, `CAL:SAVE` | Act on all four local inputs | Act on all four local inputs |
| `CAL:VOLT` | Rejected; select one input | Rejected; select one input |

### Direct RS485 frames

V5.3.0 removes request IDs. Use one external controller, either USB or RS485,
and one outstanding bus command. Requests end with LF; replies end with CRLF.

    Request:  2 MEAS:VOLT? 1
    Reply:    2 OK 1.234500

    Request:  2 INSTR:GAIN 4,1
    Reply:    2 OK

    Request:  2 INSTR:GAIN 3,1
    Reply:    2 ERR -224,"Illegal parameter value"

The labels are illustrative. A unicast address is 1–32. Queries return OK plus data;
setters return OK after execution. Failures return ERR plus the current error
code/message and enter the instrument error queue. There is no early receipt ACK.
An address-changing command acknowledges at its original destination address.

The complete physical reply must finish within 300 ms of reception, including
time already spent in receive buffers. The line retains the conservative receive
timestamp of the batch containing its first byte; later fragments do not restart
the budget. This check runs once LF completes the request; incomplete-line expiry
is not implemented. A hardware timer gates transmit-enable,
including during CPU/flash stalls and masked interrupts. Expired replies are
suppressed. The controller timeout is 400 ms. Recovery retains the old 400 ms
window, discards data until 100 ms continuous quiet, then clears unfinished
frames with NUL followed by LF. Startup uses the same passive guard.
Do not automatically repeat commands that change settings after a timeout.

Malformed framing, oversized lines and foreign addresses are discarded.
Address 0 selects the silent broadcasts described below; there is no CRC.
The completion envelope applies only to unicast RS485; USB SCPI setters remain silent. The USB gateway consumes ACKs and
forwards query data or queues the peer's error.

See [the interface and deadline design](id-free-rs485.md).

## Broadcast trigger and configuration

V5.7.0 reserves **destination address 0** for a small set of broadcasts. Every
listening board processes the same LF-terminated frame. **No board sends any
reply**, including ACK, ERR or query data. Only these four commands are allowed:

| Direct RS485 frame | USB command on gateway address 1 | Action on every board |
| --- | --- | --- |
| `0 *TRG` | `BROAD:TRIG` | Start all four ADCs in single-shot mode |
| `0 INSTR:GAIN <gain>,<ch>` | `BROAD:GAIN <gain>,<ch>` | Set gain: 1, 2, 4 or 8 |
| `0 INSTR:DR <rate>,<ch>` | `BROAD:DR <rate>,<ch>` | Set rate: 15, 60 or 240 SPS |
| `0 INSTR:MODE <mode>,<ch>` | `BROAD:MODE <mode>,<ch>` | Set mode: 0 single-shot or 1 continuous |

For these commands, `ch` is **0–4 on both interfaces**: 0 selects all four
inputs on each board; 1–4 selects the same physical input on each board.
For example, `0 INSTR:GAIN 8,0` sets every input on the bus to gain 8.
`0 INSTR:GAIN 2,3` changes only input 3 on every board.

USB `BROAD:*` commands require gateway address 1. The gateway sends one
address-0 frame and applies the operation to its own ADCs after transmission
succeeds. They are silent USB setters. A failed or busy transmission queues a
local error and skips local execution; peers may already have seen a partial
transmission, so verify state after recovery. Ordinary USB `*TRG` and channel-0
commands remain local. `BROAD:*` wrappers cannot themselves be sent over RS485.

There is **no fixed post-broadcast guard or acknowledgement wait**. Once the
frame finishes transmitting and the driver returns to receive mode, the
controller can send the next request. Startup and failed-transmission recovery
still use the existing recovery rules. The receiver still rejects a completed
request aged 300 ms or more from its first-byte receive timestamp; this age
limit does not delay fresh broadcasts.

A trigger starts conversion, rather than waiting for the result. At 15 SPS the
nominal conversion interval is about 67 ms; the local-trigger example uses
120 ms with margin. Direct RS485 clients may poll `MEAS:VOLT? 0` on each address
and retry after a completed error-1001 reply until ready. USB clients should
allow the conversion interval before querying, because a not-ready USB query
returns no data and queues error 1001. Increasing the data rate reduces the
conversion interval. Reading never triggers another conversion.

Example through USB gateway address 1:

```scpi
BROAD:DR 240,0
BROAD:GAIN 1,0
BROAD:TRIG
```

After conversion, read USB channels 0 (the gateway's four inputs), then 5–8,
9–12, etc. for the other boards. Direct RS485 controllers instead send
`0 *TRG`, then individually query `1 MEAS:VOLT? 0`, `2 MEAS:VOLT? 0`, etc.
Wait for each unicast completion before sending another request.

One shared trigger frame avoids serially triggering every board and reduces
start-time spread. The maximum spread across boards is **not hardware-qualified**;
firmware load, I2C dispatch and ADC oscillator differences still affect it.
A read immediately after a trigger can legitimately be not ready.

Broadcast queries, address changes, calibration operations, identity commands,
reset, bootloader entry and other commands are rejected without a reply. Invalid
arguments and execution failures also remain silent and queue an error locally.
Silence does not establish receipt or success on every board. Verify individual
settings using unicast configuration queries; USB can read remote settings with
global channel numbers. `SYST:ERR?` over USB reads only the gateway's error queue;
direct RS485 can query each board's queue separately. There is no all-board
atomic success guarantee.

Use one controller (USB or direct RS485). Keep broadcast bursts bounded: receive
buffers are finite, and continuous flooding can overrun them. Update every board
to V5.7.0 or later before relying on broadcasts; earlier firmware ignores address 0.
The host helper `RS485Client.broadcast(command)` sends one validated address-0
frame without waiting for replies; `request(address, command)` remains unicast.

## Complete command list

All arguments shown are required. Replies below describe USB. A dash means no
USB reply; addressed RS485 setters return OK and queries wrap their data in OK.
Channel arguments follow the rules above: USB `ch` is 0–128; RS485 `ch` is
0–4. USB `BROAD:*` also uses local 0–4. Commands requiring a single input reject 0
on both interfaces. Broadcasts never return replies over RS485.

| Command | Parameters / meaning | Successful reply |
| --- | --- | --- |
| `*IDN?` | Read manufacturer, model, serial and firmware version | Four comma-separated fields |
| `*RST` | Reload stored calibration/address; reset ADC settings and LED | — |
| `*CLS` | Clear this board's error queue | — |
| `*TRG` | Trigger all four local ADCs and select single-shot mode | — |
| `BROAD:TRIG` | Trigger all boards; USB gateway address 1 only | — |
| `BROAD:GAIN <gain>,<ch>` | Broadcast gain 1/2/4/8; local `ch`: 0–4; USB gateway only | — |
| `BROAD:DR <rate>,<ch>` | Broadcast rate 15/60/240 SPS; local `ch`: 0–4; USB gateway only | — |
| `BROAD:MODE <mode>,<ch>` | Broadcast mode 0/1; local `ch`: 0–4; USB gateway only | — |
| `SYST:ERR?` | Remove the oldest error | `code,"message"` |
| `INSTR:LED <state>` | `state`: 0=off,1=on | — |
| `MEAS:VOLT? <ch>` | Read calibrated board-input voltage | One or four voltages |
| `MEAS:VOLT:ADC? <ch>` | Read raw ADC-input voltage | One or four voltages |
| `INSTR:GAIN <gain>,<ch>` | `gain`: 1, 2, 4 or 8 | — |
| `INSTR:GAIN? <ch>` | Read confirmed ADC gain | One or four integers |
| `INSTR:DR <rate>,<ch>` | `rate`: 15, 60 or 240 samples/second | — |
| `INSTR:DR? <ch>` | Read confirmed conversion rate | One or four integers |
| `INSTR:MODE <mode>,<ch>` | `mode`: 0=single-shot,1=continuous | — |
| `INSTR:MODE? <ch>` | Read confirmed conversion mode | One or four integers |
| `CAL:VOLT <ch>,<actual1>,<measured1>,<actual2>,<measured2>` | Apply two-point calibration in RAM; USB `ch`: 1–128, RS485 `ch`: 1–4 | — |
| `CAL? <ch>` | Read calibration coefficients | `offset,gain`, or four such pairs |
| `CAL:RESET <ch>` | Restore nominal calibration in RAM | — |
| `CAL:SAVE <ch>` | Save selected calibration to flash | — |
| `INSTR:RS485:SET <address>` | Set this board's live address: 1–32 | — |
| `INSTR:RS485?` | Read this board's live address | One integer |
| `INSTR:RS485:SAVE` | Save this board's live address to flash | — |
| `SYST:SER:SET <serial>,<hardware>` | Set serial and hardware major.minor while unlocked; USB only | — |
| `SYST:SER:LOCK` | Finalize manufacturing by locking identity; USB only | — |
| `SYST:SER:LOCK?` | Read persistent identity lock; USB only | `0` unlocked or `1` locked |
| `SYST:BOOT` | Enter the existing USB bootloader; USB only | — |

## Identification, reset and trigger

### `*IDN?`

Returns `A2D Electronics,4CH Isolated ADC,<serial>,FW:V5.7.0 HW:<major>.<minor>`. A provisioned serial
uses seven digits YYWWNNN for newly manufactured units, retaining leading zeros.
Existing four-digit identities remain unchanged. An unprovisioned unit reports
`UNASSIGNED`. This command does not change settings or clear errors.

### `*RST`

This is a settings reload, not an MCU reboot. It turns the LED off, restores
gain 1 / 15 SPS / continuous conversion on every input, and reloads saved
calibration and the saved RS485 address. Unsaved calibration/address changes
are discarded. Serial identity and queued errors are preserved. A reload or
ADC-reset failure queues error 1004. Read `SYST:ERR?` to check for failure.

### `*CLS`

Clears the entire local error queue. It does not reset measurements, calibration,
address, serial or ADC configuration. Existing errors are lost when cleared;
read them first if they are needed for diagnosis.

### `*TRG`

Starts a single-shot conversion on all four local ADCs. It also changes every
ADC's mode to 0, including inputs previously in continuous mode. It does not
return readings or wait for all conversions to finish before accepting the
next command. Measurement queries return immediately; allow the configured
conversion interval before reading. At 15 SPS allow 120 ms, including margin,
before the first read. A trigger failure queues error 1002.

USB example: send the first two lines, wait 120 ms at 15 SPS, then send the query:

```scpi
INSTR:GAIN 1,0
*TRG
MEAS:VOLT? 0
```

Use `INSTR:MODE 1,0` to resume continuous conversion. There is no channel
parameter for `*TRG`. Use `BROAD:TRIG` through the USB gateway for a chain-wide
trigger, or `0 *TRG` directly over RS485.

### `INSTR:LED <state>`

Sets the local indicator LED: 0=off or 1=on. The setting is temporary and `*RST`
turns it off. There is no LED query command.

## Measurements and ADC settings

### `MEAS:VOLT? <ch>` and `MEAS:VOLT:ADC? <ch>`

`MEAS:VOLT?` returns the calibrated voltage at the board input. `MEAS:VOLT:ADC?`
returns the voltage at the ADC input, with PGA gain accounted for, before
divider/calibration correction. Both report volts to six decimal places, a
reporting increment of 0.000001 V (1 µV). This retains more of the existing ADC
result; actual ADC resolution, noise and accuracy depend on hardware settings
and calibration. Calibration coefficient queries retain five decimal places.

```text
Command: MEAS:VOLT? 1
Reply:   1.234500

Command: MEAS:VOLT:ADC? 0
Reply:   0.438100,0.832300,1.226600,1.620800
```

The labels are not transmitted. Group readings are taken sequentially from
the four ADCs; they are not a guaranteed simultaneous sample. A measurement
query does not itself trigger a new single-shot conversion. Use `*TRG` when
a new single-shot acquisition is required.

Measurement queries never start conversions or wait for readiness. Completed
samples are cached per input and invalidated by configuration changes and
triggers. Configuration readback also preserves completed samples because
reading the ADC consumes its new-result flag. Without a completed sample,
reads report error 1001.
An ADC/I2C failure or configuration mismatch queues 1001, with no partial group
reply. Numerical output outside the formatter's supported range queues -222.
Calibration point limits are not clamps on measurement results; negative
readings can be returned. Electrical input ratings are separate from the
calibration validation bounds below.

### `INSTR:GAIN <gain>,<ch>` and `INSTR:GAIN? <ch>`

Select or read ADC PGA gain 1, 2, 4 or 8. This is distinct from the calibration
scale coefficient returned by `CAL?`. Higher PGA gain reduces the ADC input
span. The default after power-up or `*RST` is 1. The setting is not saved.

```scpi
INSTR:GAIN 4,1
INSTR:GAIN? 1
```

The query returns `4` after a successful setting. `INSTR:GAIN? 0` returns four
values, for example `4,1,1,1` over USB.

### `INSTR:DR <rate>,<ch>` and `INSTR:DR? <ch>`

Select or read 15, 60 or 240 samples/second. These are ADC conversion rates,
not guaranteed USB transaction rates. The default is 15. The setting is not saved.

```scpi
INSTR:DR 60,0
INSTR:DR? 0
```

The USB query returns `60,60,60,60` after all four settings succeed.

### `INSTR:MODE <mode>,<ch>` and `INSTR:MODE? <ch>`

Select or read 0=single-shot or 1=continuous conversion. The default is 1. The
setting is not saved. Writing ADC configuration can start an incidental
conversion, which single-shot reads discard until an explicit `*TRG`.
After triggering, wait for completion before reading; repeat reads return that
completed shot until another trigger or configuration change.

```scpi
INSTR:MODE 0,0
*TRG
MEAS:VOLT? 0
INSTR:MODE? 0
INSTR:MODE 1,0
```

Wait for conversion completion between `*TRG` and `MEAS:VOLT?`.
The mode query returns `0,0,0,0`; the last setter resumes continuous conversion.

Configuration queries check actual ADC readback against the configuration
known to the firmware. They do not trigger conversions or wait for conversion
readiness. A failed readback or a failed configuration write queues 1002.
Group writes are attempted on every selected input: an I2C failure can leave
some inputs changed and others unchanged. Query the group after recovering
from the failure; group setters are not a rollback transaction.

## Calibration

### `CAL:VOLT <ch>,<actual1>,<measured1>,<actual2>,<measured2>`

Applies one input's two-point calibration immediately in RAM. The parameter
order is **channel, actual1, measured1, actual2, measured2**.

- `actual1`, `actual2`: known reference voltages at the board input, in volts.
- `measured1`, `measured2`: corresponding uncalibrated ADC-input readings from
  `MEAS:VOLT:ADC?`, in volts.
- `ch`: one input: USB 1–128 under the addressing rules, RS485 1–4; 0 is invalid.

The coefficients implement:

```text
gain   = (actual2 - actual1) / (measured2 - measured1)
offset = measured2 - actual2 / gain
board_input_volts = (raw_adc_volts - offset) * gain
```

The offset is in **raw ADC volts**, not board-input volts. Both points may be
supplied in either order, provided the calculated coefficients pass validation.

| Validation item | Inclusive limit |
| --- | --- |
| Each actual reference point | 0–5 V at the board input |
| Each measured point | -2.048 to +2.048 V at the ADC input |
| Measured-point separation | At least 0.001 V in magnitude |
| Actual-point separation | Nonzero |
| Calculated scale coefficient | Nominal 2.818181818 ±10%; approximately 2.536364–3.100000 |
| Calculated offset | -0.25 to +0.25 raw ADC volts |

All points and coefficients must be finite. Limits are evaluated using
single-precision arithmetic. A rejected calibration leaves the previous
coefficients unchanged. Nonfinite/conversion-invalid points queue -128;
out-of-range points or coefficients queue -222.

Illustrative calculation for input 1:

```scpi
CAL:VOLT 1,0,0,2.75,1
CAL? 1
SYST:ERR?
```

Expected query replies are `0.00000,2.75000` and `0,"No error"`, assuming the
queue was empty beforehand. These numbers are a syntax example, not reference
measurements for your board. For real calibration, acquire the two measured
points from the actual device while applying known reference voltages.

The setting is temporary until `CAL:SAVE` is sent.

### `CAL? <ch>`

Returns **offset first, gain second**, each to five decimal places. Example
nominal response for one input: `0.00000,2.81818`.

Over USB, `CAL? 0` returns eight comma-separated values:

```text
offset1,gain1,offset2,gain2,offset3,gain3,offset4,gain4
```

This is readback, not a direct coefficient-setting interface. The rounded text
does not preserve the full precision of coefficients stored internally.

### `CAL:RESET <ch>`

Restores nominal scale 2.818181818 and offset 0 in RAM for the selected input,
or all local inputs with USB channel 0. It neither saves the new values nor
erases serial identity. To discard this temporary reset, use `*RST`; to make
the nominal calibration persistent, follow with `CAL:SAVE`.

### `CAL:SAVE <ch>`

Saves the selected input's current calibration to flash, or all four local
inputs with USB channel 0. Other unsaved inputs are not saved by a single-input
save. Saving calibration does not save a changed RS485 address. Storage failure
queues -320; this command sends no acknowledgement.

After applying a calibration, a typical USB verification sequence is:

```scpi
SYST:ERR?
CAL? 1
CAL:SAVE 1
SYST:ERR?
*RST
CAL? 1
SYST:ERR?
```

Read only after query lines. Confirm every error read returns `0,"No error"`
and the coefficients survive the settings reload. If older errors exist, read
them first so they are not confused with the result of this operation.

## Address, serial number and firmware updates

### `INSTR:RS485:SET <address>`

Changes the receiving board's live address to 1–32 immediately. It is temporary
until saved. Through USB, choose address 1 for a board that must forward to a
chain. On direct RS485, subsequent requests must use the new destination address;
local channel numbers 1–4 stay the same. There is no acknowledgement to this setter.

### `INSTR:RS485?`

Returns the receiving board's current live address as one decimal integer.
It does not report every address on a chain.

### `INSTR:RS485:SAVE`

Saves the live address to flash. It does not save unsaved calibration changes.
Storage failure queues -320. Example over USB:

```scpi
INSTR:RS485:SET 2
INSTR:RS485?
INSTR:RS485:SAVE
SYST:ERR?
*RST
INSTR:RS485?
```

Both address queries should return `2`; confirm an empty error queue as well.
Assign distinct addresses to boards sharing an RS485 bus.

### `SYST:SER:SET <serial>,<hardware>` — USB only

Manufacturing command to provision serial and hardware revision together, for
example `SYST:SER:SET 2649001,1.0`. Serial is exactly seven digits, `YYWWNNN`.
`YY` is the ISO week-year 2000–2099; `WW` is a valid ISO week for that year
(01–52, or 53 where applicable); `NNN` is the sequence 001–999 within that week.
ISO weeks start Monday, and the ISO week-year can differ from the calendar year
around New Year. Manufacturing assigns and tracks the weekly sequence; firmware
does not allocate numbers or check other units for duplicates. Existing four-digit
identities remain readable and locked; this command does not renumber them.
Hardware is major.minor, with major 1-65535 and minor 0-65535. Both values are
persistent immediately; no save command is needed. They may be corrected while
`SYST:SER:LOCK?` returns `0`. After `SYST:SER:LOCK`, every identity-setting
attempt queues 1003, including the same pair. Locking is a separate final
manufacturing step; programming identity alone does not lock it.

The setter is silent. Check `SYST:ERR?`, read `*IDN?`, and verify again after
`*RST`. The [provisioning helper](../tools/provision_identity.py) performs these
checks and requires `--hardware-revision` for this firmware. Calibration and
address operations retain identity. A mass erase can remove it; this is not
hardware OTP. RS485 use is rejected with -200.

Hardware revision is read within the fourth `*IDN?` field; there is no separate
`SYST:HW` command. See [hardware identity and migration](hardware-identity.md).

### `SYST:SER:LOCK` and `SYST:SER:LOCK?` — USB only

A factory-default unit starts unlocked (`0`). Program serial and hardware,
complete calibration and testing, then finalize manufacturing:

```scpi
SYST:SER:LOCK
SYST:ERR?
SYST:SER:LOCK?
```

The lock setter is silent. Read `0,"No error"` and lock status `1`, then verify
again after `*RST`. Locking requires both identity fields to be assigned;
otherwise it queues -200 and leaves the unit unlocked. A storage failure queues
-320. Retrying the lock is safe, including after an interrupted attempt.
A successful lock is mirrored to both settings pages. An interrupted attempt
may already be locked, so check status and retry the lock after a failure.

There is no unlock command or `0` parameter. Power cycles, `*RST`, calibration
operations and address changes retain the lock. Previously assigned older
identities migrate as locked; unassigned units remain unlocked. All three
identity commands are USB-only; addressed RS485 use returns -200. The same
normal firmware handles editable manufacturing and locked field operation.
The programmed flag is stored in the CRC-protected flash settings journal,
which provides EEPROM-like persistence; it is not hardware OTP protection.

### `SYST:BOOT` — USB only

Requests entry into the installed Maple USB bootloader. It sends no reply;
the application COM port disconnects. Use the supplied USB updater to select
the correct device, transfer the image and verify identity and saved settings
after the application returns. Opening the port, changing baud rate or sending
the old `1EAF` token does not request bootloader entry in this firmware.

RS485 use queues -200 without entering the bootloader. `*RST` also does not
enter the bootloader. Application restart discards unsaved runtime changes.

Follow the [USB update instructions](updating-firmware.md). Use the uploader
provided with the target firmware version; it handles the older query and
provisioning conventions during upgrades. No SWD access is needed for a normal
USB field update with the bootloader already installed.

## Errors

### `SYST:ERR?` and `*CLS`

Every `SYST:ERR?` removes the oldest queued entry and returns `code,"message"`.
When empty it returns `0,"No error"`. Read until zero to drain the queue.
`*CLS` discards all entries; it is silent on USB and returns OK on RS485.

The queue holds eight errors. Overflow preserves the oldest seven and replaces
the newest occupied slot with `-350,"Queue overflow"`. Further errors while
full retain that marker. Reading frees space for new errors.

There is one queue per board, shared between its USB and addressed RS485 access.
Reading or clearing it through either interface affects that same queue. The
USB master's queue is not an aggregate of the chain. An addressed peer's queue
can be queried directly, for example `2 SYST:ERR?` over RS485.

The queue survives USB close/open and `*RST`. It clears on `*CLS` or an MCU
restart. It is not stored in flash. Errors do not generate unsolicited messages.

| Code | Message | Meaning |
| --- | --- | --- |
| 0 | No error | Queue empty |
| -102 | Syntax error | Invalid parameter syntax/count or compound line |
| -113 | Undefined header | Unknown command, including incorrect case |
| -128 | Numeric data error | Unsupported integer syntax or failed finite real conversion |
| -200 | Execution error | USB-only command received over RS485 |
| -222 | Data out of range | Numeric/channel/calibration/output limit rejected |
| -224 | Illegal parameter value | Unsupported gain, rate or mode selection |
| -320 | Storage fault | Persistent save failed |
| -350 | Queue overflow | More errors than the queue can retain |
| -363 | Input buffer overrun | Invalid/oversized input or forwarding frame limit exceeded |
| -400 | Query error | A complete response cannot fit the reply buffer |
| 1001 | ADC read failed | Measurement acquisition failed |
| 1002 | ADC configuration failed | Configuration read/write or trigger failed |
| 1003 | Identity locked | Identity setter attempted after the programmed flag is set |
| 1004 | Settings reload failed | `*RST` could not reload/apply saved settings |
| 1101 | RS485 timeout | Forwarded command received no complete response within 400 ms |
| 1102 | RS485 write failed | A complete request or reply could not be transmitted |
| 1103 | RS485 busy | Recovery/quiet guard not yet complete |
| 1104 | RS485 reply deadline exceeded | Response could not finish within the 300 ms budget |

Positive codes are product-specific. An addressed failure returns ERR and
records the error on that peer. A USB gateway also queues the returned error
locally, for both setters and queries. Missing or expired replies instead
produce timeout error 1101 on the gateway.

V5.3.0 does not implement `*ESR?`, `*ESE`, `*STB?`, `*SRE`, `*OPC`, `*OPC?`,
operation/questionable status trees or service-request notifications. A command
not listed in the complete command list is not available.

## Settings and persistence

| Setting / state | Takes effect | Retention / save operation |
| --- | --- | --- |
| ADC gain, rate, mode | On the configuration command | RAM only; power-up and `*RST` restore 1 / 15 SPS / continuous |
| Indicator LED | On the command | RAM only; power-up and `*RST` turn it off |
| Calibration | On `CAL:VOLT` or `CAL:RESET` | RAM until `CAL:SAVE`; saved values load at power-up / `*RST` |
| RS485 address | On `INSTR:RS485:SET` | RAM until `INSTR:RS485:SAVE`; saved value loads at power-up / `*RST` |
| Serial and hardware identity | On successful provisioning | Immediately persistent; editable until manufacturing lock |
| Manufacturing programmed flag | On `SYST:SER:LOCK` | Immediately persistent; blocks all identity setters; no software unlock |
| Error queue | On a detected command/operation error | RAM; retained across USB sessions and `*RST`, cleared by `*CLS` or MCU restart |

A board without saved settings starts with address 1 and nominal calibration.
On upgrade from the old journal, saved addresses 0–31 become 1–32 once. The record
format marker prevents repeated shifts; calibration, serial identity and
hardware revision are retained. Older supported journals migrate to hardware 1.0;
the former request-ID word stores hardware identity under the new format marker.
Address 0 cannot be assigned to a board; it is reserved for broadcasts.
Channel 0 remains the local group selector within each targeted board.
When a valid saved record contains calibration outside the current coefficient
limits, affected inputs load nominal calibration and the repaired record is
saved. Check calibration after an older-version migration; see the
[update guide](updating-firmware.md).
USB disconnection/reconnection changes the communication session without
resetting live instrument settings. DTR transitions discard incomplete input,
stale pending replies and outstanding forwarded transactions. Keep DTR asserted
while communicating and deassert it before closing; changing host handles alone
is not a reliable session signal.

## Python example

Install `pyserial` in your Python environment. Replace `COM_TARGET` with the
correct device's port (`/dev/ttyACM...` on Linux). The example queries identity,
configuration, voltages and errors without changing instrument settings.

```python
import serial
import time
import re

with serial.Serial("COM_TARGET", 115200, timeout=2, write_timeout=2) as device:
    device.dtr = True
    try:
        def query(command):
            device.write((command + "\n").encode("ascii"))
            reply = device.readline()
            if not reply:
                raise TimeoutError(
                    f"No response to {command!r}; inspect SYST:ERR? after the timeout"
                )
            if not reply.endswith(b"\n"):
                raise RuntimeError("Partial reply; restore the session before continuing")
            return reply.decode("ascii").rstrip("\r\n")

        identity = query("*IDN?")
        print(identity)
        fields = identity.split(",")
        if fields[:2] != ["A2D Electronics", "4CH Isolated ADC"]:
            raise RuntimeError("Unexpected device")
        revision = re.fullmatch(r"FW:(V[0-9]+\.[0-9]+\.[0-9]+) HW:([0-9]+\.[0-9]+|UNASSIGNED)", fields[3]) if len(fields) == 4 else None
        if revision is None or revision[1] != "V5.7.0":
            raise RuntimeError("Use the manual matching the installed firmware")

        print("Gains:", query("INSTR:GAIN? 0"))
        time.sleep(.12)  # Allow startup/configuration conversion to complete.
        print("Volts:", [float(v) for v in query("MEAS:VOLT? 0").split(",")])
        for _ in range(9):  # At most eight queued entries, then the empty reply.
            error = query("SYST:ERR?")
            print("Error:", error)
            if int(error.split(",", 1)[0]) == 0:
                break
    finally:
        device.dtr = False
```

For a setter, use `device.write(b"INSTR:GAIN 2,1\n")` without reading an
acknowledgement; follow with `SYST:ERR?` and `INSTR:GAIN? 1` to verify it. On a
failed query, do not immediately retry a mutating command. After a missing-peer
timeout the firmware remains usable; query its error queue for the reason.
If framing is uncertain or a partial reply was received, end/reopen the DTR
session before issuing another query.

## Troubleshooting and compatibility

| Symptom | Check |
| --- | --- |
| No USB reply | Correct port/device, DTR asserted, LF sent, no competing serial monitor, finite host timeout |
| No USB reply after a setter | Expected; use an explicit query to verify the result |
| No reply after a query | Read `SYST:ERR?`; confirm command spelling, parameters and channel rules |
| Unexpected error when checking a command | Drain older errors first; the queue returns oldest first |
| RS485 query with channels 5–128 returns ERR | Use local 1–4, or 0 for the local group |
| Configuration differs after reconnect/reset | USB reconnect preserves live settings; `*RST` restores ADC defaults and saved calibration/address |
| Calibration/address changes lost | Send the corresponding save command and check errors before restart |
| Mode unexpectedly 0 | `*TRG` selects single-shot mode on all four ADCs |
| Missing-peer error 1101 | Check peer power, address, RS485 wiring and matching firmware; the master cannot infer why a peer stayed silent |
| Storage error -320 | A persistent save failed; inspect stored settings before retrying. Forwarding uses no flash allocation. |
| Error 1001 or 1002 | ADC acquisition/configuration failed; inspect the queue and retry only after resolving the underlying condition |
| USB port disappears after `SYST:BOOT` | Expected bootloader transition; use the supplied updater |

V4.0.0 moved measurement/calibration query markers onto headers and required
commas between arguments. V5.0.0 removed immediate error lines and provisioning
`OK` replies and added `SYST:ERR?`. Update host applications and all chain peers
together. Do not use older `MEAS:VOLT 1?`, `CAL 1?`, or channel-last calibration
examples with this firmware.

V5.1.0 changed RS485 channels to local 1–4 and enabled local channel 0 groups.
V5.2.0 changes board addresses to 1–32, with address 1 as the USB gateway. USB
global channel numbers remain 1–128. Saved old addresses shift up by one once
during upgrade, preserving their USB channel groups. Use the current updater and
update all bus peers; older addressing formats cannot be mixed with this one.
The new settings format is not readable by older firmware; the updater blocks
such downgrades.

For maintenance details, see [syntax migration](scpi-syntax.md),
[error handling and qualification](scpi-errors.md), and
[USB firmware updates](updating-firmware.md).

### V5.3.0 acquisition and persistence

Single-shot results require explicit `*TRG`; incidental configuration
conversions are discarded. Read after completion. In continuous mode, conversion starts when configured and
subsequent reads return the latest completed sample. *TRG starts all four ADCs
together through their I2C general-call conversion command.

Request-ID allocation and reservations are removed. The old journal word is
retained as unused data in V5.3.0; V5.4.0 repurposes it for persistent hardware
identity under a new storage marker, preserving record size and coefficient layout. Flash
save commands acknowledge over RS485 only after the write is verified.
The design target is at least 128 channel reads per second. The two-board
qualification establishes transaction capacity, not 32-board electrical loading.

### V5.4.0 hardware identity

The fourth `*IDN?` field contains both `FW:` and `HW:` revisions. Existing units
migrate to persistent hardware 1.0. Manufacturing provisions serial/hardware as
a pair; older host code that expects only a firmware token in field four must
use the new parser. Use the current uploader; downgrading below V5.4.0 is blocked
because the storage marker changed. No measurement/configuration query syntax
or RS485 envelope change is introduced by this update.

## V5.5.0 manufacturing serials

New provisioning uses YYWWNNN. Existing serials, hardware revisions, calibration
and addresses are preserved. See [identity and storage details](hardware-identity.md).
Use the updated uploader; downgrades below V5.5.0 are blocked before reset to
protect seven-digit identity records. Voltage queries include the six-decimal
reporting follow-up; the frozen V5.4.0 qualification applies to its earlier image.

## V5.6.0 explicit manufacturing lock

Identity can be corrected after programming and before final locking. Use the
normal firmware and `SYST:SER:LOCK` at the end of manufacturing. A new record
marker preserves the persistent programmed flag; older assigned identities
migrate as locked. Use the current uploader: downgrades below V5.6.0 are blocked
before reset/reload to preserve this protection. Calibration and address storage
stay in the same locations. Earlier hardware qualification applies only to its
frozen firmware image; this follow-up has separate software/build checks.

## V5.7.0 silent broadcasts

Address 0 supports trigger and gain/rate/mode setters with no RS485 replies.
USB gateway `BROAD:*` wrappers transmit once and apply locally. There is no fixed
post-broadcast guard. Identity format, manufacturing lock and unicast
completion/recovery rules are unchanged. Both units passed the
[V5.7.0 two-board hub check](V5.7.0-hub-check-2026-12-08.md), including 600 broadcast
acquisitions and restoration. Exact analog aperture remains unmeasured; later
digital timing bounds are documented below. Earlier multi-hour qualification
applies only to its frozen image.

## Development-board serial migration

Development units formerly labeled 0001 and 0003 now report 2650001 and 2650002,
respectively. Their chip-derived USB identifiers remain unchanged. Both remain
locked and run normal V5.7.0. A separate, restricted service image performed
this one-time migration while preserving calibration, hardware revision and
settings; it adds no commands to the normal command set above. See the
[development-unit ledger](development-unit-serials.json) and
[service procedure](../service/identity_migration/README.md).

## Measured collection timing

The [2026-12-09 clean eight-channel benchmark](clean-scan-benchmark-2026-12-09.md)
ran 7,200 scans through the hub using both gateway directions. Batched local-group
plus remote-channel queries collected the latest eight values in 11.37–11.49 ms
at all three ADC rates. Fresh broadcast-triggered scans, including empirically
qualified conversion allowances, had medians of 76.91–78.64 ms at 15 SPS,
28.73–28.97 ms at 60 SPS and 17.43–17.67 ms at 240 SPS. Setup and verification
queries were outside timed scans. These are bench observations, not response-time
guarantees for every installation. Faster continuous polling can repeat samples.

Recorded channel reply-arrival spread is delivery timing. The inputs were
unconnected and actual sampling-time skew remains unmeasured. See the report's
per-channel CSV and limits before using these figures for signal alignment.

## Diagnostic conversion timing results

A separate [2026-12-09 diagnostic build](adc-skew-diagnostic-2026-12-09.md)
measured command-start and RDY completion intervals without an external signal.
It found tightly grouped broadcast starts but differing conversion durations,
and drift between successive continuous conversions. Normal firmware contains
no diagnostic commands or timestamps. These are digital timing observations;
precise analog aperture remains unmeasured. Both boards were restored to normal
V5.7.0 and their original settings afterward.
