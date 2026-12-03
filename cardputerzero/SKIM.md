# SKIM notes (CardputerZero only)

Passive match on a name or UUID that is already in a received advertisement.
Nothing here starts a Bluetooth inquiry or an SDP query. A hit is low
confidence: it is queued, it does not beep, and the line is "à regarder, pas
une preuve". It is not proof of a skimmer.

| Match | What is compared | Source | Kept |
|---|---|---|---|
| HC-05 | advertised name, exact, any case | Guangzhou HC, "HC Serial Bluetooth Products" manual: factory Bluetooth name HC-05. Same default in the HC-03/05 AT command set (April 2011), `AT+NAME` default "HC-05". | yes |
| HC-06 | advertised name, exact, any case | hc01.com HC-06 user manual V2.0 (28 March 2017), section 6.2: factory name HC-06. | yes |
| RN42 | name `RN42`, or `RN42-` plus 1 to 4 hex digits | Microchip MASTERs 2012 RN lab manual, and Parallax RN-42 (#30086): default name `RN42-ABCD`, ABCD the last two MAC bytes. | yes |
| BT04-A | advertised name, exact, any case | Shenzhen DX-SMART, DX-BT04-A manual (szdx-smart.com, December 2023): Bluetooth name BT04-A, `AT+NAME` default "BT04-A". | yes |
| SPP | 16-bit UUID 0x1101 already in the advert, or the Bluetooth-base 128-bit form of that UUID | Bluetooth SIG Assigned Numbers (25 November 2026), SDP service class SerialPort, "Service Class and Profile". | yes |

Left out, because a public source does not give that string as the advertised name:

- **HC-03.** The module is real (Guangzhou HC data sheet: industrial, command set like HC-05). The shared AT command set's default device name is "HC-05", and `AT+ORGL` restores "H-C-2010-06-01". No source found that the air name is "HC-03".
- **linvor.** The older Guangzhou HC manual lists that as the HC-06 factory name. It is a different string, so it is not matched.
- **FireFly-xxxx.** Roving Networks command guide, factory default on some RN firmware. Not the RN42-ABCD form above.
- **BT04-E01.** A later DX-BT04-A reprint (v1.7) uses that default instead of BT04-A.

Also refused, and not encoded: AXON, the 49 FLOCK prefixes, UUID 0xFEAA (Eddystone), a cellular skimmer, and an overlay with no radio. Those are not visible on this device.
