# Updating firmware over USB

The V5.7.0 firmware uses one common application image with a persistent serial. It retains
the existing Maple bootloader at `0x08000000`; the application occupies
`0x08002000` through at most `0x0800F7FF`. The final two 1 KiB pages hold the
settings journal. Normal updates never replace the bootloader or those pages.

V5.2.0 uses board addresses **1–32**, with address 1 as the USB gateway.
USB channels 1–4 remain local, 5–8 select address 2, and 125–128 select address 32.
V5.3.0 removes request IDs and requires completion OK/ERR responses.
RS485 uses local channels 1–4 and remains 230400 baud, 8N1. Stop bus traffic while
upgrading, and update every gateway and peer before resuming it.

The journal keeps the same 60-byte layout and flash pages but uses a new format
marker. Trusted saved addresses 0–31 shift to 1–32 once, preserving the same USB
channel groups. Calibration and serial identity are retained. The former request-ID word is
unused in V5.3.0 and repurposed as hardware identity in V5.4.0 under a new
format marker. Supported old journals migrate to hardware 1.0. New-format units
require both serial and actual hardware revision when provisioned.
Repeated updates and `*RST` do not shift the address again. Address 0 cannot be assigned to a board; V5.7.0 reserves it for broadcasts.

Use this version's uploader: it reloads saved settings after the update and checks
the expected address shift and unchanged calibration. Firmware older than V5.2.0 cannot read the new marker;
the uploader blocks such a downgrade before reload/reset. Source-version storage
compatibility does not make older RS485 wire formats interoperable.

## Host preparation

Build using the root README. Install the appropriate Maple DFU driver on the
host. This Windows setup uses a modern `dfu-util` for physical-path discovery
and the original libusb-win32 Maple writer for transfer. Keep each executable
beside its matching USB DLL. Paths are configurable; the optional local cache
is `%USERPROFILE%/.cache/a2d-tools/dfu/{modern,maple}/dfu-util.exe`.
The modern lister tested here is dfu-util 0.11; the Maple writer comes from the
STM32duino tools 1.0.2 package. The updater verifies the writer's multiple-device
rejection support. Cross-PC driver installation is not qualified by this run.

Copy `upload.local.json.example` to `upload.local.json`. Set `port`, `serial`,
`usb_serial`, `dfu_util` and `maple_dfu_util`. Values must be strings. Do not put
`provision_serial` or `allow_settings_reset` into this file; those are explicit
one-time command-line choices. Close serial monitors, then:

```powershell
.\.venv\Scripts\python.exe tools/usb_upload.py
```

CLI arguments override local settings. `--binary` and `--version` can select an
explicit image; defaults are the CMake release output and source version.
The uploader records before/after identity and settings plus DFU logs under
an `uploads` directory next to the image. It checks the USB UID before opening
the COM port, then checks the instrument identity. After `SYST:BOOT`, it holds
the handle open until Maple DFU appears at the same physical USB path and
requires exactly one accessible Maple DFU target before transfer.
It rechecks that the freshly identified application's USB path still matches
its first snapshot before issuing any reset. The uploader records live RAM
settings separately in `before-live.json`, then sends `*RST` over that same
verified connection and reads persisted settings into `before.json`.
Unsaved calibration/address and runtime ADC settings are discarded, as they
would be by a firmware restart; nothing is implicitly saved. Post-upload
comparison uses the persisted baseline, not the old volatile state. On V5.0.0
and later, the uploader sends `*CLS` before the settings reload and queries
`SYST:ERR?` afterwards so a silent reload failure cannot pass verification.
This explicitly clears any existing error history before the update.

Use this version's uploader for the V4.0.0 syntax transition. It selects the
snapshot query spelling from the verified running version, so both the old
application and the new one can be checked during a single update. Snapshot
report keys now use `CAL? 0`, `MEAS:VOLT? 0` and `MEAS:VOLT:ADC? 0`. This host
transition support does not add legacy command aliases to the new firmware.
The provisioning tool also selects its verification protocol by running version:
V5.0.0 and later use `SYST:ERR?` plus identity readback; older versions use
their original `OK` acknowledgement.


## First transition from compiled four-digit serials

V2.1.x does not store its compiled four-digit serial in the journal. To retain
that identity, first install the published normal V5.0.1 common image using
this release's uploader. V5.0.1 supports persistent four-digit provisioning;
normal V5.7.0 manufacturing setters accept only new YYWWNNN identities.

Download [A2D_4CH_Isolated_ADC_V5.0.1.bin](https://github.com/mbA2D/A2D_4CH_Isolated_ADC/releases/download/V5.0.1/A2D_4CH_Isolated_ADC_V5.0.1.bin).
Configure the exact existing serial, USB chip UID, port and DFU paths, then run:

```powershell
python tools/usb_upload.py --binary PATH_TO_V5_0_1_BIN --version V5.0.1 --provision-serial
```

The uploader identifies the same physical unit, migrates its old journal,
provisions the explicitly selected four-digit serial, reloads settings and
verifies it. Then upload the V5.7.0 binary normally, without `--provision-serial`.
The second update retains the stored identity, infers hardware 1.0 for this
supported legacy board generation, shifts the old address once, and preserves
its identity protection. A separate one-time serial-renumbering build is not
needed for this upgrade path.

**This checkpoint is only for older compiled-serial firmware.** Already
persistently provisioned units update directly to V5.7.0. Do not downgrade a
new-format unit to V5.0.1; the uploader blocks unsafe downgrades. Fresh V5.7.0
manufacturing provisions YYWWNNN and actual hardware revision after the initial
SWD installation, then explicitly locks identity.

Do not downgrade to V2.1.x after provisioning: it cannot read the new 60-byte
journal. The saved V2.2.0 common-image checkpoint understands that serial-bearing
format, but cannot read the one-based address marker introduced in V5.2.0.
V1 upgrades additionally require explicit `--allow-settings-reset` and
recalibration because their storage format differs. Very old firmware may
need one direct-PC transition to install the hub-safe disconnect sequence.

The current calibration policy is also enforced when settings load. An older
coefficient outside the documented gain/offset limits is replaced with nominal
calibration for that input, while trusted serial/address metadata is
retained. The updater reports the changed calibration readback. Check `CAL? 0`
and recalibrate affected inputs before relying on measurements.

## Serial clients and bootloader entry

Keep DTR high while communicating and clear it before closing. DTR transitions
clear incomplete frames, stale replies and forwarded transactions without
changing instrument settings. The board cannot infer host handle changes when
the host sends no session signal. A NUL byte followed by LF rejects an unfinished
frame. In V5.0.0 this queues error -363 without sending a reply; read it with
`SYST:ERR?` once framing is restored.

`SYST:BOOT` followed by LF (or CRLF) is USB-only. The application stops USB,
holds D+ low for 500 ms and resets into Maple. Legacy `1EAF` reset traffic is
used by the uploader only for verified applications at or below V2.1.2.
Physical unplug/replug recovery and the bootloader remain separate from the
application's `*RST`, which reloads settings and resets ADC configuration.

## Manufacturing and settings recovery

Provisioning identity is one step, not the entire functional test. Confirm ADC
reads and addressed commands against a known peer before releasing a unit.
V5.3.0 needs no ID allocation or flash write to forward commands. A missing
peer produces error 1101 after 400 ms, which verifies neither peer operation
nor measurement accuracy.

Without a valid committed record, the firmware uses nominal calibration and an
unassigned identity. Inspect and provision/recalibrate through the manufacturing
procedure. Never assume nominal calibration is the unit's previous calibration.
A valid record preserves calibration, serial and address; its old ID word is ignored.

The [historical request-ID recovery record](request-id-recovery-2026-11-22.md)
describes a pre-V5.3.0 repair. Its namespace/exhaustion restrictions no longer
apply to ID-free forwarding.

V5.3.0 snapshot tools allow conversion settling after reload; measurement commands
themselves never wait for conversion readiness.

## V5.4.0 hardware identity

The four-field identity now ends with `FW:V5.4.0 HW:1.0` on existing units.
Host tools parse both legacy and composite revision fields. Manufacturing uses
`SYST:SER:SET NNNN,<major>.<minor>`; the helper requires an explicit
`--hardware-revision`. Normal updates need no provisioning flag and preserve
serial, hardware, calibration and address. The uploader verifies hardware
identity and blocks downgrades below V5.4.0 before reset/reload.
See [the identity/storage details](hardware-identity.md).

## V5.5.0 YYWWNNN serials

The uploader accepts an exact seven-digit YYWWNNN identity, or an existing
four-digit identity for updates. Keep serial values quoted as strings in JSON
to preserve leading zeros. New manufacturing provisioning requires a valid ISO
week-year/week and sequence 001–999, plus the actual hardware revision.

```powershell
.\.venv\Scripts\python.exe tools/provision_identity.py --port COM_TARGET --serial 2649001 --usb-serial TARGET_UID --hardware-revision 1.0
```

The stored serial word distinguishes new dated identities from unchanged legacy
identities. Record size and calibration layout remain unchanged. V5.5.0-to-older
downgrades are rejected before reload/reset because older firmware cannot read
new serial words. V5.6.0 adds the editable manufacturing phase below.

## V5.6.0 manufacturing programmed flag

The same normal firmware supports both factory programming and locked field use.
Blank units start unlocked. `SYST:SER:SET` saves serial/hardware together but
leaves them editable. After calibration and production tests, finalize explicitly:

```powershell
.\.venv\Scripts\python.exe tools/provision_identity.py --port COM_TARGET --serial 2649001 --usb-serial TARGET_UID --hardware-revision 1.0 --lock
```

Without `--lock`, the helper verifies identity and leaves the current lock state
unchanged. With `--lock`, it verifies identity, locks it, reloads settings and
verifies the persistent lock. Retrying with the same locked identity skips the
identity setter and safely retries locking. A locked mismatch is rejected.
`SYST:SER:LOCK?` reads 0/1. No unlock command exists. Calibration/address operations
retain the programmed flag. The lock does not prevent firmware updates.

Existing provisioned identities migrate as locked, preserving their values and
calibration. Previously unassigned identities migrate unlocked. The new format
marker is `0x36444341`; the record remains 60 bytes. The updated uploader blocks
V5.6.0-to-older downgrades before reset/reload because older firmware does not
preserve this lock. Factory erasure can remove identity, calibration and the
flag; this is flash-backed settings protection, not hardware OTP.
