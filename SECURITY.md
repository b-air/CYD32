<!-- SPDX-License-Identifier: AGPL-3.0-only -->
<!-- SPDX-FileCopyrightText: 2026 CYD32 contributors -->

# Security Policy

CYD32 is educational, receive-only (passive) radio sonar firmware for the
ESP32-2432S028 ("Cheap Yellow Display") and the M5Stack StopWatch.

## Supported versions

Only the latest published firmware test prerelease (`vX.Y.Z-testN`, the
newest one on the [Releases page](https://github.com/b-air/CYD32/releases))
is tracked. Earlier test prereleases and untagged or locally built images
are not tracked. There is no stable release yet;
every published build is a prerelease.

## Reporting a vulnerability

Use GitHub private vulnerability reporting: open the Security tab on this
repository, then **Report a vulnerability**, or go to
https://github.com/b-air/CYD32/security/advisories/new

Do not open a public issue for a security report. Reports are handled on
a best-effort basis. There is no response SLA and no bug bounty.

## Releases and OTA

Firmware images are **not signed**. Each release includes a `SHA256SUMS`
file so the downloads can be checked for integrity. Install a release over
USB first.

OTA is **unsigned, LAN-only, for my own devices** (README, *Updating over
the local network*). It is off at every boot. A physical gesture on the
device (press and hold MENU > OTA for 3 seconds) opens one 5-minute session
with a red banner. During the session the device joins the Wi-Fi network
set over USB serial as a client (no access point), answers only private
addresses on its own subnet, and requires the 10-character token shown on
its screen (5 wrong tokens close the session). The uploader supplies the
image SHA-256, which is checked before ESP-IDF image validation and before
the boot slot is switched; a new image stays pending until its boot
self-test passes, otherwise the bootloader rolls back
(`src/ota_portal.cpp`, `src/main.cpp`). The device does not authenticate
who built an image: anyone with physical access, the LAN and the token can
install any firmware during an open session. End-to-end OTA with rollback
has not yet been confirmed on hardware.

USB flashing remains possible at all times: CYD32 does not enable Secure
Boot or flash encryption, and it burns no eFuse.

## Scope

In scope: vulnerabilities in this repository's firmware that affect a
device running the latest tracked test prerelease, including an OTA
session that opens without the on-device gesture, accepts an upload
without the session token, from a non-local address or outside the
session, or installs an image whose SHA-256 does not match; and any
transmit behaviour outside a user-opened LAN update session.

Out of scope: third-party hardware and unofficial board variants;
user-modified firmware or images not built from this repository; the
authenticity of images uploaded during a session the user opened (OTA is
unsigned by design); issues that require physical access, including USB
reflashing; and social engineering.

## Receive-only behaviour

The firmware is designed to receive only. It listens to Wi-Fi management
frames and BLE advertisements and does not send deauth frames, probe
requests, or other unsolicited radio traffic. The documented exception
is a LAN update session opened on the device, during which it joins the
configured Wi-Fi network as a client so an image can be uploaded. RF
silence outside such a session is still to be confirmed on hardware.
