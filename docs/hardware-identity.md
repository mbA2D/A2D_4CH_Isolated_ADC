# Manufacturing identity and programmed flag in V5.6.0

The four-field identification response now includes both revisions in its last
field, for example:

```text
A2D Electronics,4CH Isolated ADC,2649001,FW:V5.6.0 HW:1.0
```

Hardware revision is unit identity, stored in flash with the serial, rather than
inferred from the running firmware. There is no `SYST:HW` command. The syntax
and case of all existing measurement/configuration commands remain unchanged.

## Manufacturing

Provision a blank unit with its actual hardware revision:

```scpi
SYST:SER:SET 2649001,1.0
SYST:ERR?
*IDN?
```

New serials are exactly seven digits, `YYWWNNN`:

- `YY`: ISO week-numbering year, interpreted as 2000–2099.
- `WW`: ISO week 01–52, or 53 only in a year that has 53 ISO weeks.
- `NNN`: 001–999, assigned by manufacturing within each ISO week.

ISO weeks begin Monday. Around New Year, use the ISO week-year rather than
the calendar year. `2649001` means 2026, week 49, sequence 001. The firmware
has no calendar or automatic sequence allocator; manufacturing tracks uniqueness.
Keep serials as strings, including leading zeros: `0001001` is preserved exactly.
Existing four-digit identities such as `0001` and `0003` are retained unchanged;
new provisioning does not renumber them or assign new four-digit identities.

Hardware is `major.minor`, with major
1-65535 and minor 0-65535. The pair is committed together, verified and mirrored
in the two-page journal. A factory-default unit starts unlocked; either value
may be corrected using the same setter until manufacturing is finalized.
Programming identity does not automatically lock it.

After calibration and production tests, set the programmed flag explicitly:

```scpi
SYST:SER:LOCK
SYST:ERR?
SYST:SER:LOCK?
```

The setter is silent. Check for `0,"No error"` and lock status `1`, and verify
again after `*RST`. `SYST:SER:LOCK?` returns `0` while unlocked. All identity
commands, including the lock query, are USB-only. Locking an unassigned unit
queues -200; storage failure queues -320. After locking, all identity setter
attempts queue 1003, even when the proposed values match. Repeating the lock
itself is safe. Normal firmware has no unlock command. A separate,
[restricted development-unit migration image](../service/identity_migration/README.md)
was used once to migrate units 0001/0003 to 2650001/2650002, retaining their lock
and settings. It is not part of the normal image or manufacturing procedure.

Calibration reset/save, address changes and settings reload retain both identity
fields and the lock. Normal firmware updates remain available after locking.
A mass erase can remove identity; this is not OTP protection.

The helper requires an explicit hardware value. Program/check identity without
`--lock` during manufacturing; add `--lock` only for the final production step:

```powershell
.\.venv\Scripts\python.exe tools/provision_identity.py --port COM_TARGET --serial 2649001 --usb-serial TARGET_UID --hardware-revision 1.0
.\.venv\Scripts\python.exe tools/provision_identity.py --port COM_TARGET --serial 2649001 --usb-serial TARGET_UID --hardware-revision 1.0 --lock
```

An unprovisioned new-format unit reports serial `UNASSIGNED` and
`FW:V5.6.0 HW:UNASSIGNED`. A future PCB must be provisioned with its actual
revision. Reporting a revision does not establish firmware compatibility with
an unqualified future circuit.

## Storage migration

The storage-format marker and hardware revision have separate meanings. The
V5.6.0 format marker is `0x36444341`; the record remains 60 bytes:

| Byte offset | Field |
| --- | --- |
| 0 | Format marker |
| 4 | Journal sequence |
| 8 | Four calibration coefficient pairs |
| 40 | One-based board address |
| 44 | Hardware major in high 16 bits, minor in low 16 bits |
| 48 | Identity word: bit 31 marks YYWWNNN, bit 30 is programmed/locked, low 30 bits hold the serial value |
| 52 | CRC32 covering the preceding fields |
| 56 | Commit marker |

Without the dated flag, serial values 0–9999 remain legacy four-digit identities.
`0xFFFFFFFF` is the unassigned sentinel and reports unlocked regardless of its
set bits. The dated flag preserves seven-digit formatting even when the year
starts with zero. No calibration or address storage moves for V5.6.0.

Existing assigned records from V5.5.0 and earlier migrate with the programmed
flag set, preserving their previous protection. Unassigned records migrate
unlocked. Serial, hardware, calibration and address retain their existing values.

The formerly unused request-counter word became hardware identity in the
V5.4.0 format and retains that meaning. Its earlier counter value is never
interpreted as hardware identity.
Supported older journals belong to the known PCB 1.0 generation and migrate to
hardware 1.0, preserving the calibration floats, serial and logical address.
Older zero-based addresses still shift once; one-based addresses do not shift
again. Interrupted migration/provisioning is covered by the journal tests.

Use the updated uploader and host identity parser. The uploader verifies hardware
identity after updates. Downgrades from V5.6.0 to older firmware are blocked
before resetting the device, because older firmware cannot preserve the new
programmed flag. Earlier hardware/date-identity downgrade guards are also retained.
Legacy identity responses remain supported by the host tools for upgrades.

Locking uses the same CRC/commit journal as other settings. A successful lock
mirrors the programmed flag to both pages. If power fails during locking, the
unit may already be locked even though the operation did not report success.
Retry the lock to finish/repair the mirror; the manufacturing helper skips the
identity setter when an already-locked identity matches its requested values.
It refuses locked mismatches and verifies identity and lock after settings reload.

## Host parsing

Continue splitting `*IDN?` into exactly four comma-separated fields. Parse
`FW:` and `HW:` within field four. `tools/device_identity.py` provides the shared
parser used by snapshots, provisioning and the uploader. A client assuming that
the entire fourth field equals `V5.x.y` must be updated.

The existing Maple bootloader is retained. No watchdog or automatic MCU-reset
recovery is introduced on hardware 1.0; reset-time RS485 DE behavior is tracked
separately in GitHub issue 3.

Both physical units passed the [V5.4.0 qualification](V5.4.0-qualification-2026-11-25.md),
including four hours through the hub, identity readback, settings reload and
preservation of their original calibration.
That frozen qualification does not cover the later follow-ups.
