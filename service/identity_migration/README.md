# One-time USB migration of the two development boards

This is a separate service build, not production firmware. The normal `release`
preset explicitly disables `A2D_IDENTITY_MIGRATION_SERVICE`; its binary remains
byte-for-byte identical to the previously tested V5.7.0 image. The service
entry points and commands are absent from that normal binary.

The only approved mappings are:

| Previous serial | New serial | USB chip identifier |
| --- | --- | --- |
| 0001 | 2650001 | 4976386E3659 |
| 0003 | 2650002 | 4977386D3659 |

The serials use ISO week 50 of 2026 and were explicitly approved by the owner.
They are allocated in [the development-unit ledger](../../docs/development-unit-serials.json).
The USB chip identifier is the existing descriptor's STM32 UID-derived value;
it and the old/new stored identity must both match. This is a service guard,
not a security boundary against installing arbitrary firmware through a debugger.
No other board, blank unit, unlocked identity or different assigned serial is accepted.

## Separate build

```powershell
.\tools\build.ps1 -Preset identity-migration-service
```

Output: `build/identity-migration-service/firmware.bin`. Do not distribute this
file as normal firmware. The service image retains the core's V5.7.0 IDN token;
verify `SERV:TYPE?`, not IDN alone, to identify it. Its reply must be
`A2D_IDENTITY_MIGRATION_20261208`.

The normal build remains:

```powershell
.\tools\build.ps1
```

Output: `build/release/firmware.bin`; it contains no migration capability.

## Service-only USB commands

| Command | Action |
| --- | --- |
| `SERV:TYPE?` | Identify this temporary service image |
| `SERV:PAGE? <0|1>` | Read the first 60 bytes of the selected settings page as 120 hex digits |
| `SERV:MIGRATE` | Apply only the fixed mapping for the executing board |

Commands use exact case, standard query-header placement and comma syntax from
the existing parser. Migration is a silent setter; check `*IDN?`, `SYST:ERR?`
and `SYST:SER:LOCK?` afterward. The service app processes USB only and never
parses or forwards RS485 requests. It retains only the normal read-only commands,
`*CLS`, settings reload and USB bootloader entry needed to inspect/update the unit.
It exposes no general unlock or arbitrary identity setter.

## Transaction and recovery

The existing CRC/commit two-page journal is reused. Only the serial word changes,
alongside the normal journal sequence/CRC. The new serial is committed with both
the dated-format flag and programmed/locked flag already set. The unit is never
persistently unlocked. Both page copies are then brought to the new identity.
Calibration floats, hardware revision and saved address are copied as raw bytes.

If interrupted, the valid committed identity is either the old locked identity
or the new locked identity. Retry the same service command to finish the mirror.
A fully completed retry performs no erase/write. The host helper accepts either
old or approved new identity so this repair can be resumed without renumbering again.
Unknown UID, mismatched serial and unassigned/unlocked identities fail without writing.
This does not change the normal manufacturing lock/provisioning behavior.

## Procedure used on 2026-12-08

1. Stop RS485 traffic; capture identity, calibration, live settings and USB location.
2. Install the separate service image using `tools/usb_upload.py --binary
   build/identity-migration-service/firmware.bin` with the exact existing serial,
   port and chip identifier. Normal uploader checks remain in force.
3. Run `tools/migrate_development_identity.py --previous-serial 0001` (or `0003`),
   with `--baseline` pointing to the captured two-unit preflight JSON and `--output`
   selecting its result directory. This saves raw journal records before writing,
   verifies both resulting copies byte-for-byte for preserved fields, checks
   retry idempotence and confirms identity/lock after `*RST`.
4. Reinstall `build/release/firmware.bin` with the normal uploader, using the new
   serial. Confirm private service commands are undefined and a normal identity
   setter returns 1003. Verify hardware, calibration and live settings against
   the baseline; restore volatile ADC configuration/address if needed.
5. Test normal USB/RS485 routing and broadcasts in both gateway directions;
   restore the original addresses and configuration.

The helper performs step 3 only. It deliberately does not automatically upload
or restore firmware; the operator must complete step 4 even after a service error.
Existing uploader resets discard unsaved RAM settings, so preserve/restore those
explicitly; the two units had saved calibration/address and default live ADC settings.

## Verification

Both boards passed the migration and normal-firmware restoration through the hub.
Both stored pages retained identical calibration, hardware and address bytes.
Both identities remain locked after settings reload and firmware restoration.
The normal image's SHA-256 remains
`b3bed8a0d2d6d8b8af1a68cb0c84a62a9ecc96a9cffaabc65a75b32600064432`.

Native checks cover all 63 flash-operation cut points in four scenarios, including
an older-format fallback page, unknown-board refusal, exact coefficients,
locked mirror recovery and repeated-command idempotence. Normal regression
checks and 75 Python tests passed. The service handler/record reads were also
exercised on both physical boards. No MCU watchdog/reset feature was added.

See [the hardware result record](../../docs/identity-migration-validation-2026-12-08.json).
