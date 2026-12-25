<!-- SPDX-License-Identifier: AGPL-3.0-only -->
<!-- SPDX-FileCopyrightText: 2026 CYD32 contributors -->
# CYD32

Educational, **passive (receive-only by default)** radio "sonar" firmware.
An optional node link (off at boot, own devices only, no third-party capture)
can send encrypted ESP-NOW frames between your own boards for presence
sensing; see [docs/NODE-LINK.md](docs/NODE-LINK.md). Two board targets are
built from this repository:

- `cyd` — ESP32-2432S028 "Cheap Yellow Display" (ILI9341 320x240, XPT2046
  touch, 4 MB flash).
- `m5stack-stopwatch` — M5Stack StopWatch Dev Kit, SKU C152 (ESP32-S3R8,
  16 MB flash, 8 MB OPI PSRAM, 466x466 round CO5300 AMOLED, CST820B touch).

It listens to Wi-Fi management frames and Bluetooth Low Energy advertisements,
draws them on a naval-sonar UI and feeds a small creature that grows as it
meets distinct radio sources. Four creatures (FENNI, LUMO, KRABBI, POULPI)
hatch, idle and react; they grow with unique detections (24 h address dedup)
and take on a Cthulhu form as they meet drones broadcasting Remote ID.
On the StopWatch the v7 sprites are reused and upscaled with an integer
nearest-neighbour blit at 3x (192 px) into a PSRAM buffer.

## Download (current test build: `v0.2.0-test7`)

**[`v0.2.0-test7`](https://github.com/b-air/CYD32/releases/tag/v0.2.0-test7)** — pre-release, 30 Nov 2026,
commit `b834095c04fd`. **Unsigned, not tested on hardware yet.** Install it
over USB first; later updates can use the unsigned LAN OTA (see *Updating over
the local network* below). The repository is public: the links below open
without signing in to GitHub. There is no "Latest" release (all builds are
pre-releases), so use these links directly.

| Board | Firmware (direct link) | Size | SHA-256 |
|---|---|---|---|
| CYD | [`firmware-cyd.bin`](https://github.com/b-air/CYD32/releases/download/v0.2.0-test7/firmware-cyd.bin) | 1,623,680 bytes | `99fcdcf6f3fa38e537937e66ace6cda04954137f0b33d7639485940b34820cff` |
| StopWatch | [`firmware-m5stack-stopwatch.bin`](https://github.com/b-air/CYD32/releases/download/v0.2.0-test7/firmware-m5stack-stopwatch.bin) | 1,729,872 bytes | `d98b2490347496e61d1c95319b501c66a58a6e351464443d5a1166b4d566357e` |

- **Already on `v0.2.0-test6`?** Flash only the firmware file above at
  `0x10000`, without Erase all (the other three files did not change):
  [docs/INSTALL.md](docs/INSTALL.md#already-on-v020-test6-update-with-one-file).
- **First install:** four files per board (bootloader, partitions, boot_app0,
  firmware), step by step in [docs/INSTALL.md](docs/INSTALL.md).
- All checksums: [`SHA256SUMS`](https://github.com/b-air/CYD32/releases/download/v0.2.0-test7/SHA256SUMS).
  Version history: [CHANGELOG.md](CHANGELOG.md).

## Screens (captured on `v0.2.0-test6`)

Host renders of the real firmware UI code (LVGL 9.2.2 on a PC, example data,
not photos of the hardware), captured on `v0.2.0-test6`; `v0.2.0-test7`
screens are not captured yet. All of them are in
[`docs/screenshots/v9/firmware-host-b6/`](docs/screenshots/v9/firmware-host-b6/).

| CYD | StopWatch |
|---|---|
| ![CYD sonar, all devices](docs/screenshots/v9/firmware-host-b6/cyd-01-sonar-all.png) | ![StopWatch sonar, all devices](docs/screenshots/v9/firmware-host-b6/sw-01-sonar-all.png) |
| SONAR, mode ALL | SONAR, mode ALL |
| ![CYD sonar, TRK mode, beep on](docs/screenshots/v9/firmware-host-b6/cyd-02-sonar-filtered-trk.png) | ![StopWatch sonar, TRK mode, beep on](docs/screenshots/v9/firmware-host-b6/sw-02-sonar-filtered-trk.png) |
| SONAR, mode TRK, proximity beep on | SONAR, mode TRK, proximity beep on |
| ![CYD dashboard, WIFI view](docs/screenshots/v9/firmware-host-b6/cyd-04-dash-wifi.png) | ![StopWatch dashboard counters](docs/screenshots/v9/firmware-host-b6/sw-03-dash-counters.png) |
| DASH, WIFI view | DASH, COUNTERS page |
| ![CYD menu](docs/screenshots/v9/firmware-host-b6/cyd-07-menu-beep-on.png) | ![StopWatch menu](docs/screenshots/v9/firmware-host-b6/sw-07-menu-beep-on.png) |
| MENU (6 entries, BEEP ON) | MENU (6 entries, BEEP ON) |
| ![CYD creature, size 4](docs/screenshots/v9/firmware-host-b6/cyd-13-creature-stage4.png) | ![StopWatch creature, FEED](docs/screenshots/v9/firmware-host-b6/sw-14b-creature-feed-chomp.png) |
| CREA, size 4 | CREA, FEED (+2 XP) |

From `v0.2.0-test3` the boot, sonar and (StopWatch) wardriving screens use the
v9 green phosphor radar theme: a procedural PPI scope with a 3 s clockwise
sweep, a 40 degree trailing wedge and fading echoes; yellow is reserved for
drones (#FCEE0A on both boards). The StopWatch boot screen shows the M5Stack
logo; every other StopWatch screen is phosphor green on black, and the screens
with the 4 tabs (SONAR / DASH / CREA / MENU) use the curved tab band. On the CYD the remaining
screens use the same phosphor tokens (README section 7 of the design). The
first screen after boot is the SONAR; the creature (CREA tab) starts as an egg
that hatches at the first device, then grows with detections. Design
reference renders and older host renders are archived in
[`docs/screenshots/v9/`](docs/screenshots/v9/) (EXAMPLE DATA).

## What it does (and does not do)

- Wi-Fi: promiscuous mode filtered to **management frames only** (beacons, probe
  requests/responses). DATA frames are dropped by the driver filter. Frame
  contents are not kept.
- BLE: **passive** scan (no scan requests). The NimBLE central/peripheral/broadcaster
  roles are compiled out, so no GATT connection is possible.
- Never transmits on its own: no `esp_wifi_80211_tx`, no deauth, no spam, no jamming.
  Radio emission happens only after a gesture on the device: the Wi-Fi client
  connection of a LAN update session (see *Updating over the local network*),
  or the optional node link to your own paired boards (ESP-NOW, encrypted,
  EU channels 1-13, 20 dBm cap; [docs/NODE-LINK.md](docs/NODE-LINK.md)).
- MAC addresses are replaced by `SHA-256(random per-boot salt || MAC)`. The salt
  lives in RAM only, so IDs cannot be linked across reboots.
- **Nothing is stored by default**: no flash or SD logging. On CYD, wardriving
  export (phase 3) will only write to the local microSD card on request, never
  upload. The StopWatch has no microSD slot: wardriving there logs to a fixed
  RAM table of salted IDs (cleared at reboot, oldest dropped when full), never
  to flash, NVS or a network.
- Remote ID (ASTM F3411) over Wi-Fi (beacon vendor IE, or NAN Service Discovery
  action frames) and over BLE is counted as drones.
- The sonar radius is the smoothed RSSI. The angle is **indicative**: an
  unsalted FNV-1a hash of the address, identical on every CYD32, not a
  direction (see [docs/SONAR.md](docs/SONAR.md)).
- TRK / META / FLOCK badges come from a small documented signature set
  ([docs/SIGNATURES.md](docs/SIGNATURES.md)). Navigation, menu and dashboard:
  [docs/NAVIGATION.md](docs/NAVIGATION.md).

## Status (phase 2 MVP)

| Feature | State |
|---|---|
| Boot, display, touch, tab bar | done |
| Sonar (7 modes: ALL / WIFI / BLE / RID / FLOCK / TRK / META), device details, proximity beep | done (modes and beep hardware untested) |
| Passive Wi-Fi mgmt + BLE scan, hashed IDs | done |
| Creature (4 lineages; hatches at 1 device, sizes 2/3/4 at 30/60/120 devices in the last 3 min, shrinks again; Cthulhu at 1/3/6/10/15 drones) | done |
| About screen (licence, version, commit, source) | done |
| Unsigned LAN-only OTA (physical gesture, session token, SHA-256), A/B slots, rollback | done (hardware untested) |
| Trackers / Meta / Flock badges, dashboard (counters; WIFI / BLE / RID / TAGGED / LOG views) | done (hardware untested) |
| Remote ID field decoding (position, operator) | phase 3 |
| Wardriving on StopWatch (RAM-only, salted IDs, cap 1024) | done (no GPS / no export; hardware untested) |
| M5Stack StopWatch target (round HUD, dual firmware) | done (v8 round HUD; hardware untested) |

## Hardware notes

CYD, pin map (single-USB ESP32-2432S028): TFT on HSPI (SCK 14, MOSI 13, MISO 12,
CS 15, DC 2, BL 21), touch on its own SPI (SCK 25, MOSI 32, MISO 39, CS 33,
IRQ 36). Touch calibration is in `src/hw.cpp`. The optional proximity beep uses
the SPEAK connector (GPIO 26): plug a small speaker or buzzer there; the board
has none of its own.

StopWatch (verified against the official M5Stack documentation): ESP32-S3R8,
16 MB flash, 8 MB OPI PSRAM (`qio_opi`). CO5300 QSPI on G39 CS, G40 SCK,
G38 TE, G41/G42/G46/G45 data; display reset on M5IOE1 PYG5. CST820B touch on
G47 SDA, G48 SCL, G13 INT; touch reset on M5IOE1 PYG4. KEYA (yellow) is GPIO2 and is NEXT; KEYB (blue) is GPIO1 and is SELECT (held: see docs/NAVIGATION.md).
The power button is not mapped (the PMIC handles on/off). There is no microSD.
M5Unified and M5GFX drive the panel, touch and buttons. The native 466x466
round HUD is in `src/ui_round.cpp` (metrics in `include/ui_layout_round.h`).
Approved layout mockups (example data, not device captures) are in
`docs/design/stopwatch-v8/`. The CYD 320x240 layout stays in
`include/ui_layout_cyd.h` and `src/ui.cpp`.

## Build

```bash
pip install --require-hashes -r requirements.txt
pio run -e cyd                      # .pio/build/cyd/firmware.bin
pio run -e m5stack-stopwatch        # .pio/build/m5stack-stopwatch/firmware.bin
```

Versions are pinned in `platformio.ini`. Build-time options (environment
variables): `CYD32_VERSION`, `CYD32_COMMIT`, `CYD32_SOURCE_URL`. No key is
read or embedded at build time.

## First flash (USB, from a computer)

Step-by-step guide for both boards (web flasher, every field, serial console,
troubleshooting): **[docs/INSTALL.md](docs/INSTALL.md)**.

The first install must be done over USB from a computer:

```bash
pio run -e cyd -t upload                       # CYD
pio run -e m5stack-stopwatch -t upload         # StopWatch (bootloader at 0x0)
```

or with esptool and the four release files for the board (bootloader,
partitions, boot_app0, firmware; see `docs/RELEASING.md`). There is no merged
image. The bootloader goes at 0x1000 on the CYD (ESP32) and at 0x0 on the
StopWatch (ESP32-S3); on both, partitions go at 0x8000, boot_app0 at 0xe000 and
the app at 0x10000. Flash settings: CYD `dio` / `40m` / `4MB`, StopWatch
`dio` / `80m` / `16MB` (as in the image headers). Browser
flashers need Web Serial (Chrome or Edge on a computer); iOS has no Web Serial.
USB flashing always remains possible: CYD32 burns **no eFuse**, and uses no
Secure Boot and no flash encryption.

## Updating over the local network (OTA)

> **Unsigned, LAN-only, for my own devices.** The device does not check who
> built an image. Anyone who can touch the device, open a session and read the
> token on its screen can install any firmware on it while the session is
> open. Use it only on your own devices and on a network you trust.

**Install this version over USB** (see *First flash* above), not with the OTA
of an earlier build. Once it runs, later updates can use the LAN session below.

### 1. Set the Wi-Fi network (once, over USB)

OTA joins an existing Wi-Fi network as a client; the device never creates an
access point. Connect the board over USB, open the serial console (115200 baud
on CYD; USB CDC on the StopWatch, e.g. `pio device monitor`) and send:

```
ota-wifi ssid <network name>
ota-wifi pass <WPA2 passphrase>
```

The network is stored in the device's NVS (never in the firmware image or
this repository). `ota-wifi show` prints the SSID (never the passphrase);
`ota-wifi clear` erases both. The scanner never uses this network: outside an
update session the radio stays receive-only.

### 2. Open a session on the device (physical gesture)

OTA is **off at every boot**. MENU > OTA, then **press and hold the red
"Hold 3 s to open" button for 3 seconds** (touchscreen on both boards; the
label counts down, releasing early does nothing). Then:

- scanning stops, the device joins the network and a red **OTA OPEN -
  UNSIGNED** banner stays on screen for the whole session;
- the screen shows a random **10-character token** (new for every session,
  hardware RNG, letters and digits without look-alikes), the device's URL
  `http://<ip>/update`, the time left and the wrong-token count.

The session closes after **5 minutes**, after a successful update, on
**Close** (touch; KEYA long press on the StopWatch), or after **5 wrong
tokens**. Closing wipes the token and reboots the device into the normal
receive-only mode.

### 3. Upload from a computer on the same network

```bash
BIN=.pio/build/cyd/firmware.bin        # or .pio/build/m5stack-stopwatch/firmware.bin
IP=192.168.1.50                        # shown on the device
TOKEN=ABCDEFGHJK                       # shown on the device
SHA=$(sha256sum "$BIN" | cut -d' ' -f1)   # macOS: shasum -a 256 "$BIN" | cut -d' ' -f1
curl -sS -H "X-CYD32-Token: $TOKEN" -H "X-CYD32-SHA256: $SHA" \
     -F "fw=@$BIN;type=application/octet-stream" "http://$IP/update"
```

Use the application image (`firmware.bin`), not the bootloader, partition
table or `boot_app0` files. The reply is `installed, rebooting` (HTTP 200),
a downgrade prompt (HTTP 202, confirm on the touchscreen) or the reason for
the rejection.

### What the device checks

- **LAN only**: it answers only requests from a private address (RFC 1918
  or link-local) on its own subnet, with `Host` equal to its IP address. No
  access point, no cloud endpoint, no download, no automatic update.
- **Token**: compared in constant time; 5 wrong tokens close the session.
- **SHA-256** of the received bytes must match `X-CYD32-SHA256`.
- **Size**: files larger than the inactive OTA slot (or smaller than 64 KB)
  are rejected.
- **ESP-IDF validation** (`esp_ota_end`: image header, segments, checksum and
  appended hash), the **board marker** (`CYD32-TARGET:<env>`; a file for the
  other board is rejected) and the **version**: an older (or unversioned)
  image is installed only after you confirm the DOWNGRADE on the touchscreen.
- Only then the boot slot is switched. On any failure the transfer is aborted
  and the written part of the slot is erased.
- **Rollback**: after the reboot the new firmware stays "pending verify" until
  its self-test passes (display, heap, scanner, about 8 s after boot); if it
  fails or hangs before its first frame, the bootloader returns to the
  previous slot.

The page at `http://<ip>/` only shows licence, version, commit, target and
source URL; scan data is never reachable over the network.

## Known TODOs

- Hardware test of `v0.2.0-test7` on both boards (not tested on hardware
  yet): StopWatch Wi-Fi start-up fix, sonar modes, dashboard views,
  proximity beep (CYD: small speaker on SPEAK), creature PET / FEED, heap use.
- Still to confirm on hardware: LAN OTA end to end with rollback, StopWatch
  battery reading, RAM-only wardriving, RF silence outside
  update mode (monitor-mode capture).
- Migrate `src/ota_portal.cpp` and `src/privacy.cpp` to the mbedTLS 3 API (the
  `*_ret` SHA-256 functions go away) before moving to arduino-esp32 3.x /
  ESP-IDF 5.

## Releases

See [docs/RELEASING.md](docs/RELEASING.md). Firmware images are not signed
and no key is used: the same `firmware-<board>.bin` is installed over USB or
uploaded in a LAN update session.

## Installation Information (AGPL-3.0 section 6)

OTA updates are unsigned (see above), and anyone can always reflash a
modified firmware over USB. If Secure Boot is ever enabled on a
device given to someone else, the means to install modified firmware on it
(keys or procedure) must be provided with it.

## Contributing

Install the pre-commit hook: `ln -s ../../hooks/pre-commit .git/hooks/pre-commit`.
It checks staged changes against a private deny-list in
`~/.config/cyd32/denylist.txt` (one fixed string per line) if present.

## Licence

Copyright (C) 2026 CYD32 contributors. AGPL-3.0-only, see `LICENSE` and `NOTICE`.
