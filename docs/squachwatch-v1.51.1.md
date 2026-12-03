<!-- SPDX-License-Identifier: AGPL-3.0-only -->
<!-- SPDX-FileCopyrightText: 2026 CYD32 contributors -->

# SquachWatch-CYD v1.51.1 — adopt / refuse

Tag read: **v1.51.1**, 30 November 2026, 19:50 Europe/Berlin, commit `f60b94f`.
Licence of that project: **GPL-3.0**. This note uses the release notes and
public facts only. No SquachWatch source was copied into this AGPL tree.

## Adopted

- **Memory on a CYD with no PSRAM.** CSI and Bluetooth do not fit together.
  SquachWatch had about 9 KB of one free block while Bluetooth was up, which
  is not enough to sense a room, and rebooted to get a larger block. PRESENCE
  releases NimBLE before it allocates a small CSI summary, and it does not
  reboot when the largest free block is already big enough. It also does not
  reboot when the block is not big enough: the screen stays on
  "PAS ASSEZ DE TRAMES".
- **OUI `B4:1E:52` and the Flock SSIDs** already listed in
  [SIGNATURES.md](SIGNATURES.md). Nothing from the 49-prefix list was added.
- **An alert queue that does not freeze the screen.** The attention line shows
  one notable contact (strongest TRK, FLOCK or Remote ID, or "rien de notable").
  When several are visible it moves on after about 4 seconds. The log keeps
  the first sighting of each.

## Refused

- **Their restart, and their 50 pings per second.** CYD32 does not associate,
  does not ping, and does not transmit to fill a quiet channel. PRESENCE reads
  HT-LTF CSI from OFDM frames already in the air, promiscuous, locked to the
  strongest beacon channel.
- **AXON.** Their notes described Cradlepoint routers more than body cameras.
  No AXON badge until a reviewed list exists.
- **The 49 Flock OUI prefixes.** Their own README says one of those prefixes
  is registered to Flock Safety. CYD32 keeps that one (`B4:1E:52`) and the
  SSIDs already documented.
- **UUID `0xFEAA` as a tracker.** It is Eddystone. Store beacons would flood
  the sonar.
- **The strings `HC-06` and `HC-03` as advertised names.** See
  [SIGNATURES.md](SIGNATURES.md). The HC-06 datasheet says the factory name is
  `linvor`; that string is encoded. `HC-03` is not, because no public source
  confirmed it on the air. SKIM stays low confidence, does not beep, and does
  not run a Bluetooth inquiry.
- **Breathing, multi-path SCOPE, and the SNEAK game.** Out of this pass.

## What this firmware does with that

PRESENCE is its own screen (MENU), not another sonar mode. The banner is
CALME, MOUVEMENT, or PAS ASSEZ DE TRAMES. About 15 seconds still learns an
empty room before movement is called. The CYD pulses a ring on MOUVEMENT
(no speaker). The StopWatch speaks only when BEEP is already armed, and its
touch stays on. Both boards stop the Bluetooth scan while the channel is locked.
