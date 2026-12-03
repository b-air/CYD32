# Badge signatures (TRK / META / FLOCK)

Source: `src/signatures.cpp`. Matching is passive and uses only fields the
scanner already receives. Nothing is stored but the badge bits. A badge means
"advertises like", not proof.

| Badge | Radio | Match | Source |
|---|---|---|---|
| TRK | BLE | 16-bit service UUID 0xFD5A | Samsung SmartTag (Bluetooth SIG assigned numbers) |
| TRK | BLE | 0xFEED, 0xFEEC, 0xFD84 | Tile |
| TRK | BLE | 0xFCB2 | DULT, cross-vendor unwanted-tracker spec (IETF draft) |
| TRK | BLE | 0xFDAE | kept from v0.2, source not documented (open question); low confidence |
| TRK | BLE | Apple company 0x004C, payload type 0x12 | Find My offline finding (AirTag and Find My accessories away from their owner) |
| META | BLE | UUID 0xFD5F, 0xFEB7, 0xFEB8 | Meta Platforms (Ray-Ban Meta glasses, also Quest) |
| META | BLE | company 0x01AB, 0x0D53 | Meta Platforms, Luxottica |
| FLOCK | Wi-Fi | OUI B4:1E:52 | IEEE MA-L registered to Flock Safety; high confidence |
| FLOCK | Wi-Fi | SSID starting "flock-" or "Flock Camera" (any case) | setup / camera hotspots; high confidence |
| FLOCK | BLE | company 0x09C8, name starting "Flock" or "Penguin" | battery packs; low confidence |
| SKIM | BLE | advertised name HC-05, linvor, RN42…, BT04-A | serial modules; low confidence; see below |
| SKIM | BLE | 16-bit UUID 0x1101 in an advertisement already received | Serial Port Profile (Bluetooth SIG); low confidence |
| RND | both | BLE random address type (not static), Wi-Fi locally administered bit | address will rotate |

Where the badges are used (batch 6): the sonar modes FLOCK, TRK and META show
only the devices with that badge; the dashboard TAGGED view lists the
non-drone devices with any of the three (RND alone does not count); the
proximity beep follows the strongest device of the current sonar mode. A
drone (Remote ID) is never TAGGED: it has its own RID mode and view.

Changes from v0.2:

- Apple payload type 0x10 (Nearby Info) is no longer a tracker: every iPhone
  sends it.
- Generic module OUIs (Espressif, Liteon and similar) are not used: they would
  tag every smart plug.

The identifiers were cross-checked against Flock-You (MIT) and SquachWatch-CYD
(GPL-3.0). No code was copied. The SSID is read only to compare it with the
two prefixes, then dropped.

High confidence is the OUI, the two SSID prefixes, the documented tracker
UUIDs and Apple Find My type 0x12. Low confidence is the Flock battery-pack
company id and names, and UUID 0xFDAE. The proximity beep follows a
low-confidence contact only when that contact is pinned.

## SKIM (reviewed queue, not a sonar mode)

SKIM is a low-confidence hint that a BLE advertisement already received looks
like a serial-port module. It does not beep, it does not start a Bluetooth
inquiry, and it is not a seventh sonar mode. The dashboard SKIM queue shows
the line "worth a look, not proof". An overlay with no radio, and a
cellular skimmer, stay invisible.

Public re-check (same rule as the table above: a name is encoded only when a
public source says that string is what the device advertises):

| Encoded | On-air string | Public source |
|---|---|---|
| yes | name `HC-05` | Guangzhou HC / ITead HC-05 datasheet, `AT+NAME` default `HC-05` |
| yes | name `linvor` | Guangzhou HC HC-06 datasheet (Mouser): factory Bluetooth name `linvor`, not `HC-06` |
| yes | name `RN42`, or `RN42-` plus 1 to 4 hex digits | Microchip / Roving Networks RN42 lab manual: default name `RN42-ABCD` |
| yes | name `BT04-A` | DX-SMART DX-BT04-A datasheet: default Bluetooth name `BT04-A` |
| yes | UUID 0x1101 | Bluetooth SIG Assigned Numbers: Serial Port, service class and profile |
| no | name `HC-06` | The model is real; the datasheet does not advertise that string |
| no | name `HC-03` | The model is real; the shared HC-03/05 command set documents the default name `HC-05`, not `HC-03` |

UUID 0xFEAA (Eddystone) is not a tracker. The FLOCK prefix list is
not used. AXON is not a badge.
