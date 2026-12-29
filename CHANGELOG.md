<!-- SPDX-License-Identifier: AGPL-3.0-only -->
<!-- SPDX-FileCopyrightText: 2026 CYD32 contributors -->
# Changelog

All builds so far are **pre-releases** for testing, with two targets each:
`cyd` (ESP32-2432S028) and `m5stack-stopwatch` (M5Stack StopWatch, C152).
The firmware is receive-only by default in every build (the optional node
link sends only after a gesture, see docs/NODE-LINK.md). The repository is public: the
release links work without signing in to GitHub.
Install steps: [docs/INSTALL.md](docs/INSTALL.md).

## Unreleased

- Additional passive maker signatures verified against the IEEE MA-L and
  Bluetooth SIG registries: Verkada (`E0:A7:00`, `0xFD3A`/`0xFD3B`/`0xFC2C`),
  Redflex (`00:30:7E`), Snap Spectacles (`0x03C2`, `0xFE45`, `98:A4:0E`),
  Teal Drones (`B0:30:C8`, kept as Wi-Fi/BLE and never counted as Remote ID
  without an ASTM F3411 frame), and PLAUD (`0x0FB2`, `9C:06:CF`, marked low
  confidence, silent and excluded from banners until observed on the air).
- Apple Find My (`0x004C` type `0x12`) now checks the payload length and
  status byte (`status & 0x30`): AirPods (`0x30`) and short near-owner
  frames with type `0x00` are ignored. A full separated frame (`0x19`) with
  type `0x00` is ambiguous, because OpenHaystack-style trackers send status
  `0x00` too, so it is kept as low-confidence `TRK` (silent, no banner).
  AirTag (`0x10`) and third-party Find My /
  AirTag 2 trackers (`0x20`) stay high-confidence `TRK` in both separated
  (`0x19`) and near-owner (`0x02`) frames. Truncated frames are ignored.
- Sober priority banner on CYD (320x240), StopWatch (466x466 round, tap or
  short A with `CLOSE` caption) and CardputerZero (320x170, short Esc):
  announced at most once per device in the 24 h / 384-entry RAM table, grouped
  into a single summary when multiple signals arrive, suppressed during boot,
  OTA, PRESENCE and help/ESC overlays, and never shown for low-confidence,
  SKIM-only or unconfirmed PLAUD signals.
- Fixed the CardputerZero priority banner, which used the LVGL clock instead
  of the clock that dates detection events and therefore did not appear on
  fbdev. Full banner queues keep their events; a device that does not fit is
  announced on a later sighting, still grouped and rate-limited. A reliable
  signal keeps its banner when the same device also carries SKIM; SKIM still
  silences the device.
- A device first heard as unconfirmed PLAUD and later seen with reliable
  evidence, or the reverse, keeps the banner and beep of that reliable
  evidence. PLAUD alone stays silent and without a banner.
- A banner event removed from the queue after 60 s without being shown can be
  announced again when its device is heard again, with the same delays.
- StopWatch: pressing A during the first 400 ms of a banner no longer changes
  the screen.
- Device lists and details show `SNAP` instead of `META` for a Snap device.
- `cardputerzero/src/live.cpp` (necessary build fix outside the initial scope):
  qualify `NodeList` and the node RSSI helpers with `cz::`
  (they are used from an anonymous namespace). Without this the
  UI target does not compile on main; the CI job builds with the UI off.
- `platformio.ini` (necessary build fix outside the initial scope): LovyanGFX
  1.2.0 and M5GFX 0.2.35, no longer available from the PlatformIO registry,
  are fetched from their official GitHub repositories, pinned to the full
  commit of each release tag. M5GFX is listed before M5Unified so only that
  copy is installed. Versions, partitions, platforms and options are unchanged.

- Remote ID (ASTM F3411) over Wi-Fi NAN is detected: a Management Action frame
  (subtype 13) carrying a NAN Service Discovery Frame whose Service Descriptor
  Attribute has the OpenDroneID Service ID is counted as a drone, on the CYD,
  the StopWatch and the CardputerZero port. Other action frames are ignored.

- New target `esp32c5-node`: headless ESP-NOW node on the ESP32-C5-DevKitC-1
  (BOOT long press, RGB LED, 2.4 GHz forced).
- Optional node link (off at boot, own devices only, no third-party capture):
  PRESENCE gets `LINK`, `NODE`, `PAIR` and `WIPE` (long holds). A node sends
  20 encrypted ESP-NOW frames per second to its paired receiver (EU channels
  1-13, channel 6, 8 dBm, 20 dBm cap); the receiver keeps one CSI baseline
  per whitelisted node and no longer shows `NOT ENOUGH FRAMES` on that link.
  Pairing: X25519 in a 30 s window, 6-digit code to compare, keys in NVS.
  See docs/NODE-LINK.md.
- CardputerZero: RSSI of your own nodes from `~/.config/cyd32/nodes.txt`
  (at most 4 addresses; every other sender is dropped).
- Sonar stays the home view. An attention line above it shows the strongest
  TRK, FLOCK or Remote ID contact, or `nothing notable`. On the CYD the CLOSE
  ring pulses while a notable is showing.
- WIFI mode and the Wi-Fi counter keep access points. Probe requests stay in
  ALL. Rotating addresses share one stable slot per kind and badge class, so
  they do not grow the creature or jump its angle.
- Both boards say `2.4 GHz only`.
- CYD mode pills. On the StopWatch, short A and short B no longer change mode;
  the next mode is a touch arc. Long A is back and long B is home, on SONAR too.
- FLOCK and TRK show high or low confidence. A beep follows low confidence only
  when that contact is pinned. Remote ID rows say `RID frame`; there is no map.
- SKIM is a queue inside DASH, not a sonar mode, and it does not beep. Reviewed
  names only (see docs/SIGNATURES.md and docs/squachwatch-v1.51.1.md).
- PRESENCE is its own screen: CSI from frames already in the air, no transmit,
  no reboot.

## v0.2.0-test7 — 30 Nov 2026 (commit `b834095c04fd`, #25, #26, #28–#31)

Unsigned. Install over USB first; later updates can use the LAN OTA session.
**Not tested on hardware yet.**

- OTA: unsigned, LAN-only, gesture-gated session on both boards (#29). MENU >
  OTA, hold the on-screen button 3 s; the device joins the Wi-Fi network set
  once over USB (`ota-wifi`), shows a token and accepts an upload with its
  SHA-256; the session closes after a successful update, Close, 5 wrong
  tokens or 5 minutes, then the device reboots. A/B slots and rollback.
  Replaces the signed OTA, the soft-AP and the one-shot unsigned mode; OTA
  signing keys and scripts removed (#30).
- CYD: the sonar is an ellipse (rx 110, ry 80); CREA drops trait ornaments,
  uses white text and stacks PET and FEED with their captions (#28).
- StopWatch: round sonar with rings 49 / 98 / 147 and a 196 px rim; on CREA,
  short A toggles PET / FEED and short B confirms the focused one (#26).
- Release workflows: firmware test pre-releases come from the fw-prerelease
  workflow (#25); build provenance uses `actions/attest` pinned by commit
  SHA (#31).
- Bootloader, partitions and boot_app0 identical to `v0.2.0-test6`: a board
  on `v0.2.0-test6` updates with the firmware file only.
- [Release](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test7)

## v0.2.0-test6 — 24 Nov 2026 (commit `8bb5917118a2`, #13)

Unsigned (USB install only). **Not tested on hardware yet.**

- StopWatch Wi-Fi start-up fix: Wi-Fi starts before BLE, real error codes and
  failing step logged, retry every 30 s; LVGL pool, detection tables and
  wardriving log in PSRAM (about 160 KB of internal RAM freed). ABOUT shows
  the Wi-Fi status and free RAM on both boards.
- Tabs SONAR / DASH / CREA / MENU; 6-entry menu (SONAR, COUNTERS, WARDRIVE,
  CREATURE, BEEP, OTA).
- 7 sonar modes (ALL, WIFI, BLE, RID, FLOCK, TRK, META): swipe on the scope,
  or hold A / B on the StopWatch. Display-only.
- Dashboard with one view at a time: WIFI, BLE, RID, TAGGED, LOG.
- Proximity beep (MENU > BEEP): StopWatch speaker; CYD on the SPEAK connector
  (GPIO 26) with a small speaker plugged in.
- Creature: larger sizes, PET forgets the 25 oldest devices, FEED drone
  animation.
- Bootloader, partitions and boot_app0 identical to `v0.2.0-test5`: a board
  on `v0.2.0-test5` updates with the firmware file only.
- [Release](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test6)

## v0.2.0-test5 — 22 Nov 2026 (commit `ad2c8c5e9939`, #11)

Unsigned. Hardware: installed over USB on both boards (23 Nov 2026), Wi-Fi OK on the CYD; on the
StopWatch Wi-Fi did not start (`W!`), fixed in `v0.2.0-test6`.

- StopWatch keys: A = next, B = select, held = back / home, A + B = menu.
- SONAR as the home screen; sonar distance from the smoothed RSSI with
  CLOSE / VERY CLOSE rings and trails; indicative angle.
- TRK / META / FLOCK badges, DEVICE DETAIL, a first dashboard, creature size
  from the devices seen in the last 3 minutes.
- Faster scanner slices (Wi-Fi 3 s / BLE 1.5 s, 125 ms channel hops).
- [Release](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test5)

## v0.2.0-test4 — 18 Nov 2026 (commit `9b467d5b01b2`, #8)

Unsigned. Hardware: the StopWatch received Wi-Fi with this build.

- StopWatch colours fixed (RGB565 byte order), full-panel layout, larger
  text, tabs on every screen, outlined menu, A / B tags at the keys, more
  reliable touch and buttons. CYD application code unchanged.
- Releases are marked pre-release, never "Latest" (#9).
- [Release](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test4)

## v0.2.0-test3 — 18 Nov 2026 (commit `c9042fc8dafe`, #6)

Unsigned. Hardware: worked on the CYD; on the StopWatch it booted but the
colours, layout, menu and touch were wrong (fixed in `v0.2.0-test4`).

- StopWatch black screen fixed (first frame drawn), Wi-Fi reception fixed
  (receive-only, management frames only, `W!` on failure), CYD touch X axis
  fixed.
- Green phosphor sonar theme on both boards.
- [Release](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test3)

## v0.2.0-test2 — 18 Nov 2026 (commit `13e5b8ab543a`, #5)

Unsigned. Hardware: StopWatch screen stayed black (fixed in `v0.2.0-test3`).

- CYD boot hang fixed (LVGL draw buffer alignment), start-up logs on the
  serial console, visible fatal errors, unsigned-update hold of 3 s.
- [Release](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test2)

## v0.2.0-test1 — 13 Nov 2026 (commit `d79be3f4d7e4`, #1 to #3)

The only build with signed images (`*-signed.bin`, for OTA). Hardware: on the
CYD the backlight came on but the screen stayed black (fixed in
`v0.2.0-test2`).

- First passive sonar firmware with signed OTA, the creatures, and the
  M5Stack StopWatch target.
- [Release](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test1)
