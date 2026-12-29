// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Passive badge signatures: TRK (item trackers), META (camera glasses),
// FLOCK (Flock Safety ALPR cameras), WATCH (Verkada, Redflex, Teal, and
// low-confidence PLAUD) and SKIM (serial modules). Pure functions over fields
// the scanner already receives; nothing is stored except the resulting bits.
//
// All identifiers are public facts verified against primary registries:
// Bluetooth SIG Assigned Numbers (company identifiers, 16-bit member service
// UUIDs) and the IEEE MA-L OUI registry, plus documented SSID / advertised-name
// patterns. Ideas were cross-checked against Flock-You (MIT), AirGuard
// (Apache-2.0) and SquachWatch-CYD (GPL-3.0); no code or tables were copied.
// Generic module-maker OUIs (Espressif, Liteon, ...) are NOT used.
// See docs/SIGNATURES.md.
#pragma once
#include <stddef.h>
#include <stdint.h>
namespace sig {
// LOW_CONF marks a match that is only a weak or unobserved public hint
// (shared company id, advertised name, undocumented 0xFDAE, PLAUD identifiers
// not yet confirmed on the air, or an unknown Find My sub-length).
// SKIM is a reviewed serial-module hint: never a sonar mode, never beeps.
// WATCH marks a verified maker signal (Verkada, Redflex, Teal, or low-conf
// PLAUD). Teal OUI never promotes a device to Remote ID (det::DRONE).
// RANDOM_ADDR is set by the scanner, not by ble().
enum Badge : uint8_t {
  TRK = 0x01,
  META = 0x02,
  FLOCK = 0x04,
  SKIM = 0x08,
  LOW_CONF = 0x10,
  WATCH = 0x20,
  RANDOM_ADDR = 0x80
};
// Identified maker for prudent banner/detail labels ("Maker ID only").
enum Maker : uint8_t {
  MAKER_NONE = 0,
  MAKER_FLOCK = 1,
  MAKER_VERKADA = 2,
  MAKER_REDFLEX = 3,
  MAKER_SNAP = 4,
  MAKER_TEAL = 5,
  MAKER_PLAUD = 6
};
const char *makerName(uint8_t maker);
// Apple Find My (company 0x004C, payload type 0x12) classifier.
// Returns TRK (high confidence), TRK | LOW_CONF (unknown sub-length with
// tracker device-type bits), or 0 (iPhone/iPad/Mac, AirPods, or truncated).
uint8_t findMy(const uint8_t *mfg, size_t mfgLen);
// mfg: manufacturer data (company id little-endian first), uuids16: every
// 16-bit service UUID advertised or carried as service data, name: advertised
// local name or nullptr. Optional mac (display order) is matched against IEEE
// MA-L OUIs only when !addrRandom (public BLE address).
uint8_t ble(const uint8_t *mfg, size_t mfgLen, const uint16_t *uuids16, int nUuids, const char *name,
            const uint8_t *mac = nullptr, bool addrRandom = false, uint8_t *makerOut = nullptr);
// mac: transmitter address (display order); ssid: SSID bytes of an access
// point frame (beacon / probe response), nullptr for client frames.
uint8_t wifi(const uint8_t mac[6], const uint8_t *ssid, int ssidLen, uint8_t *makerOut = nullptr);
}
