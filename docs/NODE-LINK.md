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
| RSSI reader | CardputerZero (AWUS dongle) | Nothing (monitor mode, receive-only) |

## Rules built into the firmware

- **Off at boot.** Nothing is sent until you start it with a gesture: a long
  hold (1.5 s) on `NODE`, `LINK` or `PAIR` on the PRESENCE screen, or a
  long press on BOOT on a headless node. Leaving PRESENCE stops the link.
- **Whitelist first.** The receiver checks the sender address against its
  paired nodes before it reads anything else (`src/node_link.cpp`,
  `src/presence.cpp`). Other frames are dropped on the spot; nothing of them
  is copied or kept.
- **Encrypted and authenticated.** ESP-NOW CCMP with a per-install PMK and a
  per-node LMK, plus an HMAC-SHA256 tag over an (epoch, counter) pair on
  every node frame. The receiver accepts only strictly increasing pairs.
- **Crypto self-test.** Before every pairing the board checks its X25519 and
  HMAC-SHA256 code against the RFC 7748 and RFC 4231 test vectors; on a
  mismatch pairing stops with `self-test`.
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

The platform is pinned (`espressif32@9.0.0`), but that release does not lock
its toolchain or Arduino framework packages: a later download can bring a
different build. Rebuild and retest after a PlatformIO package update.

## Pairing

1. Open PRESENCE on both devices. On the future node, hold `NODE` (it shows
   `NOT PAIRED`), then hold `PAIR`. On the receiver, hold `PAIR`.
   A headless node: hold BOOT 6 s (LED blinks blue).
2. Within 30 s each device first sends a commitment to an ephemeral X25519
   public key (`HMAC("CYD32-COMMIT", pub)`), and sends the key itself only
   after it holds the other side's commitment. Both compute the same secret;
   the receiver sends its PMK wrapped under that secret.
3. Both screens show `CODE 123456`. **Compare the two codes.** If they match,
   hold `PAIR` again on each device to save the keys. If they differ, do
   nothing: the window closes and nothing is saved.
4. A headless node has no screen: once exactly one receiver answered, it keeps
   listening 2.5 s; a second receiver in that time aborts the pairing. Then it
   saves the keys and goes on air. If less than 2.5 s of the window is left,
   the pairing fails and nothing is saved: start it again.

`WIPE` (4 s hold; 12 s on BOOT for a headless node) removes every link key and epoch of that device from NVS
(`Preferences::clear`). This is a logical erase: the old bytes can stay in
flash until NVS reuses the page. Only a full flash erase
(`esptool.py erase_flash`) removes them physically.

### What pairing does not protect against

- During the 30 s window an attacker in radio range could run a
  man-in-the-middle. Comparing the 6-digit codes on both screens defeats it; a
  headless node cannot compare, so only the receiver's check and the
  "exactly one answer" rule protect it.
  The code alone is short (10^6 values): without the commitment an active
  attacker could search about 10^6 X25519 keys for a matching code. The
  commitment removes that search (each key is fixed before the other side's
  key is known), and the main barrier stays the conflict check: a second
  answering device, a second commitment or a key that does not match its
  commitment aborts the pairing (`src/node_link.cpp`).
- Keys sit in NVS without flash encryption: someone holding the device can
  read them. Use `WIPE`, then a full flash erase, before giving a device away.
- The link reveals that two devices talk (addresses, timing), not what they
  say.
- Replay: every node start adds 1 to an epoch kept in NVS and written before
  the first frame; the tag covers magic, epoch and counter. The receiver
  accepts only strictly increasing (epoch, counter) pairs and keeps the last
  epoch of each node in NVS (written only when it changes, from the main loop,
  never from the Wi-Fi task). A new epoch marks the link live only after it is
  stored; a failed write is retried and nothing goes live meanwhile.
  Residual risk: the link is one-way (the receiver sends no challenge), so an
  epoch the receiver never stored can be replayed once, e.g. frames recorded
  while the receiver was off or out of range, or lost to a power cut before
  the write. After the first replay that epoch is used up. At LINK start the
  stored epoch counts as used up: **after restarting LINK, restart NODE on
  each node** (hold `NODE` again; headless node: BOOT 2 s off, then 2 s on)
  or the receiver shows `NO NODE SIGNAL`.
- CSI from a spoofed address: the receiver reads CSI from any frame that
  carries a paired node's address while that node is authenticated
  (`src/presence.cpp`, CSI callback). A device that copies the address while
  the real node runs can bias `CALM` / `MOTION`; it cannot keep a link
  alive on its own. This is inherent: the ESP32 CSI callback does not say
  whether the frame decrypted.

## CardputerZero: RSSI of your nodes

Write your node addresses (shown on the node's PRESENCE screen while
`NODE ON AIR`, or on the serial console of a headless node), one per line,
in `~/.config/cyd32/nodes.txt` (or the file named by `CYD32_NODES`). At
most 4. The helper drops every other sender as soon as it reads the address
and passes the app an index and an RSSI only. The radio line then shows
`N1 -52 N2 --`. The monitor radio hops channels, so readings come in bursts.
