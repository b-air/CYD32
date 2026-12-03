# SKIM notes (CardputerZero only)

Passive match on a name or UUID that is already in a received advertisement.
Nothing here starts a Bluetooth inquiry or an SDP query. A hit is low
confidence: it is queued, it does not beep, and the line is "worth a look, not
proof". It is not proof of a skimmer.

Public re-check (same rule: a name is encoded only when a public source says
that string is what the device advertises):

| Encoded | On-air string | Public source |
|---|---|---|
| yes | name `HC-05` | Guangzhou HC / ITead HC-05 datasheet, `AT+NAME` default `HC-05` |
| yes | name `linvor` | Guangzhou HC HC-06 datasheet (Mouser): factory Bluetooth name `linvor`, not `HC-06` |
| yes | name `RN42`, or `RN42-` plus 1 to 4 hex digits | Microchip / Roving Networks RN42 lab manual: default name `RN42-ABCD` |
| yes | name `BT04-A` | DX-SMART DX-BT04-A datasheet: default Bluetooth name `BT04-A` |
| yes | UUID 0x1101 | Bluetooth SIG Assigned Numbers: Serial Port, service class and profile |
| no | name `HC-06` | The model is real; the datasheet does not advertise that string |
| no | name `HC-03` | The model is real; the shared HC-03/05 command set documents the default name `HC-05`, not `HC-03` |

Left out, because a public source does not give that string as the advertised name:

- **FireFly-xxxx.** Roving Networks command guide, factory default on some RN firmware. Not the RN42-ABCD form above.
- **BT04-E01.** A later DX-BT04-A reprint (v1.7) uses that default instead of BT04-A.

Also refused, and not encoded: AXON, the FLOCK prefix list, UUID 0xFEAA (Eddystone), a cellular skimmer, and an overlay with no radio. Those are not visible on this device.
