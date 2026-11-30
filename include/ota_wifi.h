// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Wi-Fi network (station) used ONLY by the LAN update session (ota_portal.h).
// Set over the USB serial console, stored in NVS on the device, never in the
// firmware image. The scanner never joins any network: outside an update
// session the radio stays receive-only.
//
// Serial commands (one per line, 115200 baud on CYD, USB CDC on StopWatch):
//   ota-wifi ssid <network name>   (1-32 bytes, rest of the line)
//   ota-wifi pass <passphrase>     (WPA2, 8-63 characters, rest of the line)
//   ota-wifi show                  (prints the SSID; never the passphrase)
//   ota-wifi clear                 (erases both)
#pragma once
#include <stddef.h>
namespace ota_wifi {
constexpr size_t kSsidMax = 32, kPassMax = 63;
void begin();       // reads NVS once
bool configured();  // SSID and passphrase both set
// Copies the stored network into the caller's buffers; false if not configured.
bool load(char (&ssid)[kSsidMax + 1], char (&pass)[kPassMax + 1]);
void pollSerial();  // handles the commands above (call from loop() outside an update session)
}
