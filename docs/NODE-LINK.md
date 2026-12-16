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
| Node (NODE) | CYD, StopWatch, ESP32-C5 (`esp32c5-node`, headless) | 20 encrypted frames per second to its receiver |
| Pairing (PAIR) | all | Public-key frames, only during a 30 s window |

## Rules built into the firmware

- **Off at boot.** Nothing is sent until you start it with a gesture: a long
  hold (1.5 s) on `NODE`, `LINK` or `PAIR` on the PRESENCE screen, or a
  long press on BOOT on a headless node. Leaving PRESENCE stops the link.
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
  default, 2.4 GHz only (the dual-band ESP32-C5 is forced to 2.4 GHz). Node
  power 8 dBm by default, hard cap 20 dBm (`include/link_proto.h`,
  checked at compile time and by `scripts/guard.sh`).
- **One transmitting module.** Every ESP-NOW call and every power setting is in
  `src/node_link.cpp`; `scripts/guard.sh` fails the build otherwise.

## Headless ESP32-C5 node

Build `pio run -e esp32c5-node` (ESP32-C5-DevKitC-1). BOOT (GPIO28):
2 s = on/off, 6 s = pair, 12 s = wipe. The RGB LED blinks green on air,
blue while pairing, red on error or when not paired.

## Pairing

1. Open PRESENCE on both devices. On the future node, hold `NODE` (it shows
   `NOT PAIRED`), then hold `PAIR`. On the receiver, hold `PAIR`.
   A headless node: hold BOOT 6 s (LED blinks blue).
2. Within 30 s each device sends an ephemeral X25519 public key. Both compute
   the same secret; the receiver sends its PMK wrapped under that secret.
3. Both screens show `CODE 123456`. **Compare the two codes.** If they match,
   hold `PAIR` again on each device to save the keys. If they differ, do
   nothing: the window closes and nothing is saved.
4. A headless node has no screen: it saves the keys on its own when exactly one
   receiver answered (two answers abort), then goes on air.

`WIPE` (4 s hold; 12 s on BOOT for a headless node) erases every link key of
that device.

### What pairing does not protect against

- During the 30 s window an attacker in radio range could run a
  man-in-the-middle. Comparing the 6-digit codes defeats it on two screens; a
  headless node cannot compare, so only the receiver's check and the
  "exactly one answer" rule protect it.
- Keys sit in NVS without flash encryption: someone holding the device can
  read them. Use `WIPE` before giving a device away.
- The link reveals that two devices talk (addresses, timing), not what they
  say. Counters restart when a node restarts; after 3 s of silence the
  receiver accepts the new counter, which leaves a short replay window.

