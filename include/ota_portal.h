// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// LAN update session: UNSIGNED firmware, LAN only, for the owner's own devices.
//
// Off by default. A physical gesture on the device (hold the on-screen button
// on MENU > OTA for kHoldMs) opens ONE session of kSessionMs. While it is open:
//  - the device joins the Wi-Fi network set over USB serial (ota_wifi.h) as a
//    station; no access point is created, nothing is fetched from anywhere;
//  - HTTP on port 80 accepts requests only from a private (RFC 1918 or
//    link-local) source address on the device's own subnet;
//  - an upload must carry the per-session token shown on screen
//    (X-CYD32-Token) and the SHA-256 of the image (X-CYD32-SHA256);
//    kMaxBadTokens wrong tokens close the session.
// The image is SHA-256 checked, validated by ESP-IDF (esp_ota_end), checked
// against this board's target marker and size limits, and only then made the
// boot partition. The new firmware stays PENDING_VERIFY until its boot
// self-test passes, otherwise the bootloader rolls back (main.cpp).
// The session ends on timeout, after an update, on cancel or after too many
// wrong tokens: the token is wiped and the device reboots into the normal,
// receive-only mode. The scanner is stopped for the whole session and no scan
// data is reachable from the network.
#pragma once
#include <stdint.h>
namespace ota_portal {
enum Phase : uint8_t { IDLE, CONNECTING, WAITING, RECEIVING, VERIFYING, AWAIT_CONFIRM, SUCCESS, FAILED, CLOSED };
constexpr uint32_t kHoldMs = 3000;                     // gesture: press and hold
constexpr uint32_t kSessionMs = 5UL * 60UL * 1000UL;   // session length
constexpr uint8_t kTokenLen = 10;                      // 31^10 ~ 2^49.5
constexpr uint8_t kMaxBadTokens = 5;
struct State {
  Phase phase;
  char token[kTokenLen + 1];  // shown on screen, wiped when the session ends
  char ssid[33];
  char ip[16];
  uint32_t received;          // bytes
  uint32_t expected;          // Content-Length if known, else 0
  uint32_t remainingS;        // seconds before the session closes
  uint8_t badTokens;
  char msg[64];
};
void start();   // scanner must be stopped first; ota_wifi::configured() must be true
void loop();
void cancel();  // close the session from the device (ignored during a transfer)
const State &state();
// Touch confirmation for a downgrade (or an image without version marker).
void confirmDowngrade(bool yes);
}
