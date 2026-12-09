# V5.7.0 — silent RS485 broadcasts and persistent manufacturing identity

Released 2026-12-09. One common normal firmware image serves provisioned boards;
unit identity is stored in the settings journal rather than compiled into the image.
The release package excludes diagnostic and one-time migration builds.

## Behavior since the previous published V5.0.1 release

- RS485 uses addresses 1–32 and board-local channels 1–4, with 0 selecting the
  four local inputs. USB gateway address 1 keeps global channels 1–128 and
  translates remote channel arguments before transmission.
- Request IDs are removed. Every unicast RS485 command returns a completion
  `OK`, `OK <data>` or `ERR <code>,"message"` response. One controller uses USB
  or direct RS485, with one outstanding bus request. USB setters remain silent.
- Replies must finish within 300 ms of the conservative first-byte receive
  timestamp. A TIM3 hardware gate limits DE even during CPU/flash stalls. The
  controller timeout is 400 ms; startup/timeout recovery retains the old window,
  then requires quiet and NUL/LF resynchronization. No automatic MCU-reset
  recovery or watchdog is added on hardware revision 1.0.
- Address 0 silently broadcasts only `*TRG`, `INSTR:GAIN`, `INSTR:DR` and
  `INSTR:MODE`. The USB gateway exposes `BROAD:TRIG`, `BROAD:GAIN`, `BROAD:DR`
  and `BROAD:MODE`. There are no broadcast replies or fixed post-broadcast guard.
  Arguments are validated and all other broadcast commands are rejected.
- Measurement queries return completed cached data immediately. Single-shot
  acquisition requires an explicit trigger; reads before readiness report 1001.
  A trigger starts all four local ADCs through I2C general call. Configuration
  queries preserve completed samples instead of consuming them invisibly.
- Raw and calibrated voltage replies use six decimal places; calibration
  coefficients retain five. More displayed digits do not increase ADC accuracy.
- `*IDN?` retains four fields, with `FW:V5.7.0 HW:<major.minor>` in field four.
  Hardware revision is persistent. Newly provisioned serials use YYWWNNN with
  ISO week-year/week and weekly sequence 001–999. Ordinary upgrades retain
  existing four-digit identities.
- Normal manufacturing firmware permits `SYST:SER:SET <serial>,<hardware>` while
  unlocked, then finalizes with `SYST:SER:LOCK`. `SYST:SER:LOCK?` reports the
  programmed flag. Identity remains locked through reset, calibration/address
  changes and updates. Older assigned identities migrate locked; blank units
  start unlocked. There is no normal unlock command.

The exact case-sensitive command matching, standard query-header placement,
comma argument separators and one command per line remain in force. Full
SCPI status trees, compound commands and other deferred interface work are not
introduced. RS485 remains **230400 baud, 8N1**; USB CDC baud selection does not
set that physical UART rate.

## Upgrade notes

Update the controller software and every board on a bus together: the old
request-ID/global-channel wire format is incompatible. Stop RS485 traffic
while updating. Use this release's identified-unit uploader and follow the
[update guide](updating-firmware.md), especially for pre-provisioning firmware.

The settings journal remains two 1 KiB pages at 0x0800F800–0x0800FFFF with
60-byte records. Supported old formats migrate while preserving trusted
calibration/identity metadata; zero-based addresses shift up once. The uploader
checks stored calibration/address/hardware after updating and blocks unsafe
storage-format downgrades. Unsaved RAM settings are discarded by its explicit
settings reload; capture them first if they need restoring. Do not mass erase.
The existing Maple bootloader is retained and not included/replaced by this package.

## Verification and scope

The published normal binary is **46,268 bytes**, SHA-256:

`b3bed8a0d2d6d8b8af1a68cb0c84a62a9ecc96a9cffaabc65a75b32600064432`

Both development boards run that exact normal image through the USB hub, with
serials 2650001 and 2650002 after the separately authorized service migration.
Their identities remain locked and original calibration/hardware/settings are
preserved. The migration did not change the normal binary.

- Normal firmware: both gateway directions, 600 initial broadcast acquisitions,
  post-migration routing/broadcast checks, and 7,200 clean eight-channel scans.
- Clean scan medians: 11.37–11.49 ms continuous collection; fresh triggered
  collection including qualified waits of 76.91–78.64 ms at 15 SPS,
  28.73–28.97 ms at 60 SPS and 17.43–17.67 ms at 240 SPS.
- Separate diagnostic evidence: 480 start/ready timing captures and 17,280
  channel-conversion intervals. This measures digital timing bounds, not exact
  analog sampling aperture. Diagnostic images are not release assets.
- Native C/portable/application/UART/USB/storage regression checks passed,
  along with the Python suite. Flash-interruption checks cover journal/identity
  preservation, and package checks cover image identity and normal-only contents.

Inputs were unconnected; these tests do not establish voltage accuracy. Current
V5.7.0 has no multi-hour soak qualification. The older V5.4.0 four-hour run applies
only to its frozen image. Two-board results do not qualify 32-board electrical
loading or timing. See the accompanying qualification record and linked source
reports for measured scope and limitations.
