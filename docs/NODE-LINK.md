<!-- SPDX-License-Identifier: AGPL-3.0-only -->
<!-- SPDX-FileCopyrightText: 2026 CYD32 contributors -->
# Node link (optional, off by default)

> **Own devices only, no third-party capture.** The node link exists to sense
> presence between devices you own. It never reads, decodes or stores anyone
> else's traffic.

CYD32 is receive-only by default. The node link is the one opt-in exception:
a **node** sends small encrypted ESP-NOW frames to a **receiver** that you
paired with it, and the receiver reads the channel state (CSI) of those frames
to detect movement on that fixed path. A quiet room no longer means
`NOT ENOUGH FRAMES`, because your own node supplies the frames.

| Role | Boards | What it sends |
| --- | --- | --- |
| Receiver (LINK) | CYD, StopWatch | Only 802.11 link-layer ACKs to its paired nodes |
| Node (NODE) | CYD, StopWatch | 20 encrypted frames per second to its receiver |
| Pairing (PAIR) | all | Public-key frames, only during a 30 s window |
| RSSI reader | CardputerZero (AWUS dongle) | Nothing (monitor mode, receive-only) |

## Rules built into the firmware

- **Off at boot.** Nothing is sent until you start it with a gesture: a long
  hold (1.5 s) on `NODE`, `LINK` or `PAIR` on the PRESENCE screen.
  Leaving PRESENCE stops the link.
- **Whitelist first.** The receiver checks the sender address against its
  paired nodes before it reads anything else (`src/node_link.cpp`,
  `src/presence.cpp`). Other frames are dropped on the spot; nothing of them
  is copied or kept.
- **Encrypted and authenticated.** ESP-NOW CCMP with a per-install PMK and a
  per-node LMK, plus an HMAC-SHA256 tag and a counter on every node frame.
- **Keys from the device, never from the source.** Keys are drawn from the
  hardware RNG with the radio on and kept in NVS (namespace `cyd32link`). No
  key is in the repository. `include/secrets.h` is optional, git-ignored,
  and holds no key (see `include/secrets.h.example`).
- **No raw data stored or sent.** CSI and RSSI are reduced to one number in
  RAM. Nothing goes to flash, SD or the network.
- **EU radio settings.** Country `EU`, channels 1-13, link channel 6 by
  default, 2.4 GHz only (dual-band chips are forced to 2.4 GHz). Node
  power 8 dBm by default, hard cap 20 dBm (`include/link_proto.h`,
  checked at compile time and by `scripts/guard.sh`).
- **One transmitting module.** Every ESP-NOW call and every power setting is in
  `src/node_link.cpp`; `scripts/guard.sh` fails the build otherwise.

## Pairing

1. Open PRESENCE on both devices. On the future node, hold `NODE` (it shows
   `NOT PAIRED`), then hold `PAIR`. On the receiver, hold `PAIR`.
2. Within 30 s each device sends an ephemeral X25519 public key. Both compute
   the same secret; the receiver sends its PMK wrapped under that secret.
3. Both screens show `CODE 123456`. **Compare the two codes.** If they match,
   hold `PAIR` again on each device to save the keys. If they differ, do
   nothing: the window closes and nothing is saved.

`WIPE` (4 s hold) erases every link key of
that device.

### What pairing does not protect against

- During the 30 s window an attacker in radio range could run a
  man-in-the-middle. Comparing the 6-digit codes on both screens defeats it; a second
  answering device aborts the pairing.
- Keys sit in NVS without flash encryption: someone holding the device can
  read them. Use `WIPE` before giving a device away.
- The link reveals that two devices talk (addresses, timing), not what they
  say. Counters restart when a node restarts; after 3 s of silence the
  receiver accepts the new counter, which leaves a short replay window.

## CardputerZero: RSSI of your nodes

Write your node addresses (shown on the node's PRESENCE screen while
`NODE ON AIR`, or on the serial console of a headless node), one per line,
in `~/.config/cyd32/nodes.txt` (or the file named by `CYD32_NODES`). At
most 4. The helper drops every other sender as soon as it reads the address
and passes the app an index and an RSSI only. The radio line then shows
`N1 -52 N2 --`. The monitor radio hops channels, so readings come in bursts.
