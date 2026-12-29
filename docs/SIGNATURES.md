<!-- SPDX-License-Identifier: AGPL-3.0-only -->
<!-- SPDX-FileCopyrightText: 2026 CYD32 contributors -->
# Badge signatures (TRK / META / FLOCK / WATCH / SKIM)

Source: `src/signatures.cpp`. Matching is passive and uses only fields the
scanner already receives. Nothing is stored in flash or SD: only in-RAM badge
and maker bits are kept. A badge or maker prefix means "advertises like this
manufacturer", never proof of an active camera filming or recording.

## Primary-source table

All IEEE OUIs below were verified directly against the official IEEE MA-L
24-bit registry (`standards-oui.ieee.org/oui/oui.csv`; none are MA-M or MA-S)
and are matched only on globally unique addresses (`(mac[0] & 0x02) == 0`,
public BLE addresses only). All Bluetooth SIG company IDs and 16-bit member
service UUIDs were verified directly against the Bluetooth SIG Assigned Numbers
YAML files (`bitbucket.org/bluetooth-SIG/public`).

| Badge | Maker | Radio | Match | Primary source | Confidence | Beep | Banner |
|---|---|---|---|---|---|---|---|
| TRK | — | BLE | 16-bit UUID `0xFD5A` | Bluetooth SIG member UUID (Samsung Electronics — SmartTag) | High | yes | yes |
| TRK | — | BLE | `0xFEED`, `0xFEEC`, `0xFD84` | Bluetooth SIG member UUIDs (Tile) | High | yes | yes |
| TRK | — | BLE | `0xFCB2` | Bluetooth SIG member UUID (Apple / IETF DULT cross-vendor) | High | yes | yes |
| TRK | — | BLE | `0xFDAE` | Bluetooth SIG member UUID (Houwa System Design; kept from v0.2) | Low | pinned only | no |
| TRK | — | BLE | Apple `0x004C`, type `0x12`, len `0x19` (29 B) or `0x02` (6 B), `(status & 0x30) == 0x10` or `0x20` | Bluetooth SIG `0x004C` + SEEMOO AirGuard / OpenHaystack Find My spec | High | yes | yes |
| TRK | — | BLE | Apple `0x004C`, type `0x12`, other intact sub-length with `(status & 0x30) == 0x10` or `0x20` | Same (conservative fallback for future Find My lengths) | Low | pinned only | no |
| META | — | BLE | UUID `0xFD5F`, `0xFEB7`, `0xFEB8`; company `0x01AB`, `0x0D53` | Bluetooth SIG (Meta Platforms, Luxottica Group) | High | yes | yes |
| META | Snap | BLE / Wi-Fi | Company `0x03C2`, UUID `0xFE45`, IEEE MA-L `98:A4:0E` | Bluetooth SIG (Snapchat Inc) + IEEE MA-L (`Snap, Inc.`) | High | yes | yes |
| FLOCK | Flock | Wi-Fi / BLE | IEEE MA-L `B4:1E:52`, SSID `flock-` / `Flock Camera` | IEEE MA-L (`Flock Safety`) + documented hotspot prefixes | High | yes | yes |
| FLOCK | Flock | BLE | Company `0x09C8`, name `Flock…` / `Penguin…` | Bluetooth SIG (`XUNTONG`, shared radio) + battery-pack names | Low | pinned only | no |
| WATCH | Verkada | BLE / Wi-Fi | IEEE MA-L `E0:A7:00`, UUIDs `0xFD3A`, `0xFD3B`, `0xFC2C` | IEEE MA-L (`Verkada Inc`) + Bluetooth SIG member UUIDs (`Verkada Inc.`) | High | yes | yes |
| WATCH | Redflex | Wi-Fi / BLE | IEEE MA-L `00:30:7E` | IEEE MA-L (`Redflex Communication Systems`) | High | yes | yes |
| WATCH | Teal | Wi-Fi / BLE | IEEE MA-L `B0:30:C8` | IEEE MA-L (`Teal Drones, Inc.`) | High | yes | yes |
| WATCH | PLAUD | BLE / Wi-Fi | Company `0x0FB2`, IEEE MA-L `9C:06:CF` | Bluetooth SIG (`PLAUD Inc.`) + IEEE MA-L (`PLAUD Inc.`) — **not yet observed on the air** | Low | never | no |
| SKIM | — | BLE | Name `HC-05`, `linvor`, `RN42…`, `BT04-A`; UUID `0x1101` | Module datasheets + Bluetooth SIG SPP | Low | never | no |
| RND | both | BLE random (non-static) / Wi-Fi locally administered bit | IEEE 802 / Bluetooth Core Spec | — | — | — |

## Apple Find My (`0x12`) rule and limits

Every iPhone, iPad, Mac and pair of AirPods also advertises Apple company ID
`0x004C` with Continuity message type `0x12`. Matching `0x12` alone turns
nearby phones and earbuds into false tracker alerts.

`sig::findMy()` inspects the payload length byte (`mfg[3]`) and the status
byte (`mfg[4]`), verified against TU Darmstadt SEEMOO Lab's AirGuard
(Apache-2.0):

- `(status & 0x30) == 0x00`, full separated frame (`0x19`, 29 B): **ambiguous**. AirGuard maps `0x00` to iPhone / iPad / Mac, but the OpenHaystack firmware templates (ESP32 `openhaystack_main.c`, micro:bit `offline-finding/main.c`, Linux `HCI.py`) send `12 19` with status byte `0x00`. Kept as **TRK | LOW_CONF**: no beep unless pinned, no priority banner.
- `(status & 0x30) == 0x00`, short near-owner frame (`0x02`): **ignored**.
- `(status & 0x30) == 0x10` — AirTag (1st gen): **TRK (high confidence)**.
- `(status & 0x30) == 0x20` — third-party Find My tracker / AirTag 2nd gen: **TRK (high confidence)**.
- `(status & 0x30) == 0x30` — AirPods: **ignored**. No source found that puts `0x30` on a tracker clone.

Full length checks are enforced before reading: `0x19` (separated / offline
finding) requires `mfgLen >= 29`; `0x02` (near owner) requires `mfgLen >= 6`.
Truncated frames are ignored. An unknown intact sub-length carrying tracker
device-type bits (`0x10` or `0x20`) is kept as `TRK | LOW_CONF` (no beep,
no priority banner).

Known limits:
- An unpaired / factory-reset AirTag out of the box advertises Apple Proximity
  Pairing (`0x07`), not Find My (`0x12`), and is not matched here.
- Rotating BLE private addresses share one `rotatingGroupId` slot per
  (kind, role, badge class), so a second rotating AirTag seen in the same
  24 h window shares the tracker slot and will not trigger a second banner.
  Banner wording therefore says "Item tracker nearby", never "new tracker".

## Teal Drones vs. Remote ID

A Teal Drones IEEE MA-L match (`B0:30:C8`) stays a `WIFI` or `BLE` entry
with the `WATCH` badge. It is **never** promoted to `DRONE` (`CAT_RID` /
`droneEver`) unless the device actually transmits an ASTM F3411 Remote ID
frame (Wi-Fi Beacon IE, Wi-Fi NAN Action, or BLE service data `0xFFFA`).

## Priority banner (RAM only)

- Announces each eligible high-confidence device (Remote ID, high-confidence
  `TRK`, `FLOCK`, `META`, `WATCH`) at most once per 24 h sliding window
  in the 384-entry in-RAM uniqueness table (cleared on reboot; nothing is
  persisted).
- Uses a separate flag (`kFlagBannered`) from the log flag (`kFlagLogged`),
  so a device first heard as `LOW_CONF` and later confirmed at high
  confidence gets its banner once on upgrade.
- `LOW_CONF`, `SKIM`-only and unconfirmed `PLAUD` never trigger a banner.
- If separate advertisements from the same device carry an unconfirmed
  `PLAUD` hint and other reliable evidence, in either order, the reliable
  evidence keeps its banner and beep. `SKIM` still silences the device.
- The detection buffer and the UI queue hold 16 events each. A device that
  does not fit stays unannounced and is retried on a later sighting. The
  displayed count is the number of events actually queued.
- All three UIs use `millis()`, the clock that dates detection events.
- Suppressed during `BOOT`, `UPDATE_CONFIRM`, `OTA`, `PRESENCE`, and
  CardputerZero help / ESC overlays; pending items older than 60 s or no longer
  visible are dropped on exit. Such an item was never shown, so a later
  sighting can announce it again, respecting the boot grace and cooldown.
- Multiple arrivals during boot grace (15 s) or while a banner is showing /
  cooling down (10 s) collapse into a single summary banner.

## SKIM (reviewed queue, not a sonar mode)

SKIM is a low-confidence hint that a BLE advertisement already received looks
like a serial-port module. It does not beep, it does not start a Bluetooth
inquiry, and it is not a sonar mode. If the same device also carries reliable
`TRK`, `FLOCK`, `WATCH` or `META` evidence, that evidence still gets a
priority banner, but the device remains silent.

| Encoded | On-air string | Public source |
|---|---|---|
| yes | name `HC-05` | Guangzhou HC / ITead HC-05 datasheet, `AT+NAME` default `HC-05` |
| yes | name `linvor` | Guangzhou HC HC-06 datasheet (Mouser): factory Bluetooth name `linvor`, not `HC-06` |
| yes | name `RN42`, or `RN42-` plus 1 to 4 hex digits | Microchip / Roving Networks RN42 lab manual: default name `RN42-ABCD` |
| yes | name `BT04-A` | DX-SMART DX-BT04-A datasheet: default Bluetooth name `BT04-A` |
| yes | UUID `0x1101` | Bluetooth SIG Assigned Numbers: Serial Port, service class and profile |
| no | name `HC-06` | The model is real; the datasheet does not advertise that string |
| no | name `HC-03` | The model is real; the shared HC-03/05 command set documents the default name `HC-05`, not `HC-03` |

UUID `0xFEAA` (Eddystone) is not a tracker. Generic module-maker OUIs
(Espressif, Liteon, etc.) are not used. AXON is not a badge.
