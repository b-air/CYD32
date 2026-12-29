// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "signatures.h"
#include <ctype.h>
#include <string.h>
namespace {
// --- TRK: item trackers ---------------------------------------------------
// Bluetooth SIG 16-bit UUIDs: 0xFD5A Samsung Electronics (SmartTag),
// 0xFEED / 0xFEEC / 0xFD84 Tile, 0xFCB2 Apple / DULT (IETF "Detecting
// Unwanted Location Trackers", cross-vendor). 0xFDAE (Houwa System Design in
// BT SIG member UUIDs) is kept from v0.2 as low confidence.
const uint16_t kTrkUuid[] = {0xFD5A, 0xFEED, 0xFEEC, 0xFD84, 0xFCB2};
constexpr uint16_t kTrkUuidLow = 0xFDAE;
// Apple Inc. (Bluetooth SIG company 0x004C) Continuity Find My (type 0x12).
// Layout after 2-byte company id: [2]=0x12, [3]=payload length (0x19 = 25 B
// separated/offline finding, 0x02 = 2 B near-owner short frame), [4]=status.
// Status bits 5..4 (status & 0x30), verified against TU Darmstadt SEEMOO
// AirGuard: 0x00 = iPhone/iPad/Mac, 0x10 = AirTag, 0x20 = third-party Find My
// tracker / AirTag 2nd gen, 0x30 = AirPods.
constexpr uint16_t kApple = 0x004C;
constexpr uint8_t kFindMy = 0x12;
constexpr uint8_t kFindMyLenSeparated = 0x19;  // 25-byte payload -> 29 B total mfg
constexpr uint8_t kFindMyLenNear = 0x02;       // 2-byte payload  ->  6 B total mfg
constexpr uint8_t kFindMyTypeMask = 0x30;
constexpr uint8_t kFindMyAirTag = 0x10;
constexpr uint8_t kFindMyAccessory = 0x20;
// --- META: camera glasses / wearables -------------------------------------
// Bluetooth SIG member UUIDs: 0xFD5F Meta Platforms Technologies (Ray-Ban
// Meta), 0xFEB7 / 0xFEB8 Meta Platforms, 0xFE45 Snapchat Inc (Spectacles).
// Bluetooth SIG company ids: 0x01AB Meta Platforms, 0x0D53 Luxottica Group,
// 0x03C2 Snapchat Inc.
const uint16_t kMetaUuid[] = {0xFD5F, 0xFEB7, 0xFEB8};
const uint16_t kMetaCompany[] = {0x01AB, 0x0D53};
constexpr uint16_t kSnapCompany = 0x03C2;
constexpr uint16_t kSnapUuid = 0xFE45;
// --- WATCH: Verkada, Redflex, Teal Drones, PLAUD --------------------------
// Bluetooth SIG member UUIDs registered to Verkada Inc.:
const uint16_t kVerkadaUuid[] = {0xFD3A, 0xFD3B, 0xFC2C};
// Bluetooth SIG company id registered to PLAUD Inc. (not yet confirmed on air
// -> always LOW_CONF, silent, no banner):
constexpr uint16_t kPlaudCompany = 0x0FB2;
// --- FLOCK: Flock Safety cameras ------------------------------------------
// BLE company 0x09C8 (XUNTONG, shared radio) and names "Flock..." /
// "Penguin..." remain low confidence.
constexpr uint16_t kFlockCompany = 0x09C8;
// --- IEEE MA-L (24-bit) OUI registry --------------------------------------
// Verified directly in standards-oui.ieee.org/oui/oui.csv (all MA-L, none
// MA-M or MA-S). Matched only on globally unique addresses ((mac[0] & 2) == 0).
struct OuiRule {
  uint8_t oui[3];
  uint8_t badge;
  uint8_t maker;
  bool lowConf;
};
const OuiRule kOuiRules[] = {
    {{0xB4, 0x1E, 0x52}, sig::FLOCK, sig::MAKER_FLOCK, false},    // Flock Safety
    {{0xE0, 0xA7, 0x00}, sig::WATCH, sig::MAKER_VERKADA, false},  // Verkada Inc
    {{0x00, 0x30, 0x7E}, sig::WATCH, sig::MAKER_REDFLEX, false},  // Redflex Communication Systems
    {{0x98, 0xA4, 0x0E}, sig::META, sig::MAKER_SNAP, false},      // Snap, Inc.
    {{0xB0, 0x30, 0xC8}, sig::WATCH, sig::MAKER_TEAL, false},     // Teal Drones, Inc. (never Remote ID)
    {{0x9C, 0x06, 0xCF}, sig::WATCH, sig::MAKER_PLAUD, true},     // PLAUD Inc. (unobserved on air)
};
// Bluetooth SIG Serial Port Profile (0x1101). Matched only when a BLE
// advertisement already carries it. No Classic inquiry is ever started.
constexpr uint16_t kSppUuid = 0x1101;

bool startsWithNoCase(const char *s, size_t n, const char *prefix) {
  const size_t m = strlen(prefix);
  if (n < m) return false;
  for (size_t i = 0; i < m; i++)
    if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i])) return false;
  return true;
}
template <size_t N> bool inList(uint16_t v, const uint16_t (&l)[N]) {
  for (uint16_t x : l) if (x == v) return true;
  return false;
}
bool ieq(const char *a, const char *b) {
  if (!a || !b) return false;
  while (*a && *b) {
    if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++)) return false;
  }
  return *a == *b;
}
bool skimName(const char *name, size_t n) {
  if (!name || !n) return false;
  if (ieq(name, "HC-05") || ieq(name, "linvor") || ieq(name, "BT04-A") || ieq(name, "RN42")) return true;
  if (n < 6 || n > 9) return false;
  if (strncasecmp(name, "RN42-", 5) != 0) return false;
  for (size_t i = 5; i < n; i++)
    if (!isxdigit((unsigned char)name[i])) return false;
  return true;
}
const OuiRule *matchOui(const uint8_t *mac) {
  if (!mac) return nullptr;
  // Locally administered / randomized addresses never match IEEE MA-L blocks.
  if (mac[0] & 0x02u) return nullptr;
  for (const auto &r : kOuiRules) {
    if (mac[0] == r.oui[0] && mac[1] == r.oui[1] && mac[2] == r.oui[2]) return &r;
  }
  return nullptr;
}
}  // namespace

namespace sig {
const char *makerName(uint8_t maker) {
  switch (maker) {
    case MAKER_FLOCK: return "Flock";
    case MAKER_VERKADA: return "Verkada";
    case MAKER_REDFLEX: return "Redflex";
    case MAKER_SNAP: return "Snap";
    case MAKER_TEAL: return "Teal";
    case MAKER_PLAUD: return "PLAUD";
    default: return "";
  }
}

uint8_t findMy(const uint8_t *mfg, size_t mfgLen) {
  if (!mfg || mfgLen < 5) return 0;
  const uint16_t company = (uint16_t)(mfg[0] | (mfg[1] << 8));
  if (company != kApple || mfg[2] != kFindMy) return 0;
  const uint8_t subLen = mfg[3];
  const uint8_t devType = (uint8_t)(mfg[4] & kFindMyTypeMask);
  if (subLen == kFindMyLenSeparated) {
    // Full separated/offline-finding frame is 2 + 2 + 25 = 29 bytes.
    if (mfgLen < 29u) return 0;
    if (devType == kFindMyAirTag || devType == kFindMyAccessory) return TRK;
    // Type 0x00: an iPhone / iPad / Mac, but also the status byte 0x00 sent by
    // OpenHaystack firmware (ESP32, micro:bit, Linux HCI). Ambiguous: keep it
    // as a low-confidence tracker (no beep unless pinned, no banner).
    if (devType == 0x00) return (uint8_t)(TRK | LOW_CONF);
    return 0;  // 0x30: AirPods
  }
  // 0x00 = iPhone/iPad/Mac, 0x30 = AirPods: not a tracker outside the
  // ambiguous full separated frame handled above.
  if (devType != kFindMyAirTag && devType != kFindMyAccessory) return 0;
  if (subLen == kFindMyLenNear) {
    // Near-owner short frame is 2 + 2 + 2 = 6 bytes (status + hint).
    return mfgLen >= 6u ? TRK : 0;
  }
  // Unknown Find My payload length with tracker device-type bits: if the
  // declared payload is intact, keep as low-confidence (no beep, no banner).
  if (subLen >= 1u && mfgLen >= (size_t)(4u + subLen)) return (uint8_t)(TRK | LOW_CONF);
  return 0;
}

uint8_t ble(const uint8_t *mfg, size_t mfgLen, const uint16_t *uuids16, int nUuids, const char *name,
            const uint8_t *mac, bool addrRandom, uint8_t *makerOut) {
  uint8_t b = 0;
  uint8_t maker = MAKER_NONE;
  bool trkHigh = false, trkLow = false;
  bool flockHigh = false, flockLow = false;
  bool watchHigh = false, watchLow = false;
  bool skim = false;
  auto setMaker = [&](uint8_t m, bool high) {
    if (m == MAKER_NONE) return;
    if (maker == MAKER_NONE || high) maker = m;
  };
  if (mfg && mfgLen >= 2) {
    const uint16_t company = (uint16_t)(mfg[0] | (mfg[1] << 8));
    const uint8_t fm = findMy(mfg, mfgLen);
    if (fm == TRK) trkHigh = true;
    else if (fm & TRK) trkLow = true;
    if (inList(company, kMetaCompany)) b |= META;
    if (company == kSnapCompany) { b |= META; setMaker(MAKER_SNAP, true); }
    // XUNTONG is the radio in some battery packs, shared with other products.
    if (company == kFlockCompany) { flockLow = true; setMaker(MAKER_FLOCK, false); }
    // PLAUD Bluetooth SIG company id (not yet confirmed on air -> LOW_CONF).
    if (company == kPlaudCompany) { watchLow = true; setMaker(MAKER_PLAUD, false); }
  }
  if (uuids16 && nUuids > 0) {
    for (int i = 0; i < nUuids; i++) {
      if (inList(uuids16[i], kTrkUuid)) trkHigh = true;
      if (uuids16[i] == kTrkUuidLow) trkLow = true;
      if (inList(uuids16[i], kMetaUuid)) b |= META;
      if (uuids16[i] == kSnapUuid) { b |= META; setMaker(MAKER_SNAP, true); }
      if (inList(uuids16[i], kVerkadaUuid)) { watchHigh = true; setMaker(MAKER_VERKADA, true); }
      if (uuids16[i] == kSppUuid) skim = true;
    }
  }
  if (name && name[0]) {
    const size_t n = strlen(name);
    if (startsWithNoCase(name, n, "flock") || startsWithNoCase(name, n, "penguin")) {
      flockLow = true;
      setMaker(MAKER_FLOCK, false);
    }
    if (skimName(name, n)) skim = true;
  }
  // IEEE MA-L OUI match only on public (non-random) BLE addresses.
  if (mac && !addrRandom) {
    if (const OuiRule *r = matchOui(mac)) {
      if (r->badge == FLOCK) { if (r->lowConf) flockLow = true; else flockHigh = true; }
      else if (r->badge == WATCH) { if (r->lowConf) watchLow = true; else watchHigh = true; }
      else if (r->badge == META) b |= META;
      setMaker(r->maker, !r->lowConf);
    }
  }
  if (trkHigh) b |= TRK;
  else if (trkLow) b |= TRK | LOW_CONF;
  if (flockHigh) b |= FLOCK;
  else if (flockLow) b |= FLOCK | LOW_CONF;
  if (watchHigh) b |= WATCH;
  else if (watchLow) b |= WATCH | LOW_CONF;
  if (skim) {
    // A serial-module hint does not downgrade reliable evidence in the same
    // advertisement. SKIM still keeps the device silent (det::beepFollows).
    const bool reliable = (b & (TRK | META | FLOCK | WATCH)) != 0 &&
                          (b & LOW_CONF) == 0;
    b |= SKIM;
    if (!reliable) b |= LOW_CONF;
  }
  if (makerOut) *makerOut = maker;
  return b;
}

uint8_t wifi(const uint8_t mac[6], const uint8_t *ssid, int ssidLen, uint8_t *makerOut) {
  uint8_t b = 0;
  uint8_t maker = MAKER_NONE;
  if (const OuiRule *r = matchOui(mac)) {
    b |= r->badge;
    if (r->lowConf) b |= LOW_CONF;
    maker = r->maker;
  }
  if (ssid && ssidLen > 0) {
    const char *s = reinterpret_cast<const char *>(ssid);
    if (startsWithNoCase(s, (size_t)ssidLen, "flock-") || startsWithNoCase(s, (size_t)ssidLen, "flock camera")) {
      b |= FLOCK;
      b &= (uint8_t)~LOW_CONF;
      maker = MAKER_FLOCK;
    }
  }
  if (makerOut) *makerOut = maker;
  return b;
}
}
