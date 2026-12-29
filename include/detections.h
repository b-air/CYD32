// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// In-RAM table of recent detections. Nothing is persisted (no flash, no SD).
#pragma once
#include <stdint.h>
#include "signatures.h"
namespace det {
enum Kind : uint8_t { WIFI = 0, BLE = 1, DRONE = 2 };
// First-seen source types (sticky this boot). Order matches cyd32_trait_t[8].
enum Trait : uint8_t {
  TRK = 0,    // BLE item tracker
  AP = 1,     // Wi-Fi access point (beacon / probe response)
  HOT = 2,    // mobile / public hotspot heuristic
  OPEN = 3,   // open network (no privacy bit, no RSN/WPA)
  G24 = 4,    // 2.4 GHz
  G5 = 5,     // 5 GHz
  WIFI6 = 6,  // HE capabilities (802.11ax)
  WIFI7 = 7   // EHT / multi-link (802.11be)
};
constexpr uint8_t traitBit(Trait t) { return (uint8_t)(1u << (uint8_t)t); }
constexpr int kTrail = 4;
struct Entry {
  uint32_t id;        // pseudonymous id (privacy::macId, salted per boot), never a raw MAC
  uint32_t lastSeen;  // millis()
  uint32_t trailMs;   // time of the newest trail sample
  int16_t rssiQ4;     // smoothed RSSI in 1/16 dB (rssi::emaStep, fast attack)
  uint16_t bearing;   // indicative bearing 0..359 (bearing::fromMac): display only, never output
  int8_t rssi;        // last raw RSSI
  uint8_t channel;    // Wi-Fi channel, 0 for BLE
  Kind kind;
  uint8_t badges;     // sig::Badge bits (TRK / META / FLOCK / SKIM / LOW_CONF / RANDOM_ADDR)
  uint8_t traits;     // Trait bits for this device (AP, band, ...). Sticky while the slot lives.
  uint8_t trailN;
  int8_t trail[kTrail];  // previous smoothed RSSI samples, newest first
  uint8_t maker;         // sig::Maker id (uses existing tail padding, no size growth)
};
int8_t smoothed(const Entry &e);
constexpr int kMax = 96;
void begin();
// Thread-safe (called from Wi-Fi/BLE callbacks). traits: Trait bits,
// badges: sig::Badge bits (the scanner sets RANDOM_ADDR). mac is in display order.
void report(Kind k, const uint8_t mac[6], int8_t rssi, uint8_t channel, uint8_t traits = 0, uint8_t badges = 0, uint8_t maker = 0);
struct Counts {
  uint16_t wifi, ble, drone;  // currently visible (seen in last 60 s)
  uint16_t trk, meta, flock;  // currently visible devices with that badge
  uint32_t droneEver;         // unique Remote ID addresses in the 24 h window
  uint16_t unique24h;         // unique addresses in the 24 h window
  uint16_t recent3m;          // distinct devices seen in the last 3 minutes (creature)
  uint8_t seenTraits;         // first-seen source-type bits (sticky this boot)
};
Counts counts();
int recentCount();  // distinct devices in the last creature_rules::kWindowMs
// Creature PET: forget the n oldest sightings of the 3-minute window (all of
// them when fewer than n). Returns how many were forgotten. RAM only.
int forgetOldest(int n);

// Single display category (one at a time), shared by the sonar modes and the
// dashboard lists. RAM only, default ALL. Display / beep only: scanning and
// counters never stop.
enum Cat : uint8_t { CAT_ALL = 0, CAT_WIFI, CAT_BLE, CAT_RID, CAT_FLOCK, CAT_TRK, CAT_META, CAT_COUNT };
constexpr uint8_t kTagBits = sig::TRK | sig::META | sig::FLOCK | sig::WATCH;
// TAGGED (dashboard): a Wi-Fi / BLE device with a TRK, META or FLOCK badge.
inline bool isTagged(const Entry &e) { return e.kind != DRONE && (e.badges & kTagBits) != 0; }
// WIFI is access points only (beacon / probe response). A probe request, usually
// a phone, stays in ALL and is not a WIFI contact.
inline bool isAccessPoint(const Entry &e) { return e.kind == WIFI && (e.traits & traitBit(AP)) != 0; }
inline bool inCat(const Entry &e, Cat c) {
  switch (c) {
    case CAT_ALL: return true;
    case CAT_WIFI: return isAccessPoint(e);
    case CAT_BLE: return e.kind == BLE;
    case CAT_RID: return e.kind == DRONE;
    case CAT_FLOCK: return (e.badges & sig::FLOCK) != 0;
    case CAT_TRK: return (e.badges & sig::TRK) != 0;
    case CAT_META: return (e.badges & sig::META) != 0;
    default: return false;
  }
}
// Attention line: a tracker, a Flock badge, or a Remote ID frame. SKIM is not
// on that line (it is a dashboard queue and never beeps).
inline bool isNotable(const Entry &e) {
  return e.kind == DRONE || (e.badges & (sig::TRK | sig::FLOCK)) != 0 ||
         ((e.badges & sig::WATCH) != 0 && (e.badges & sig::LOW_CONF) == 0);
}
// Proximity beep. A low-confidence FLOCK or TRK is followed only when this
// contact is the pinned one. SKIM never beeps. An unpinned drone does not.
inline bool beepFollows(const Entry &e, bool pinnedThis) {
  if (e.badges & sig::SKIM) return false;
  if (e.maker == sig::MAKER_PLAUD) return false;
  if ((e.badges & sig::LOW_CONF) && !pinnedThis) return false;
  if (e.kind == DRONE && !pinnedThis) return false;
  return true;
}
// Rotating addresses (BLE private addresses, locally administered Wi-Fi) share
// one slot per kind / role / badge class. The id and the angle come from that
// slot, not from the address, so a rotation does not grow the creature and
// does not move the blip. Plain clients, trackers and SKIM hints do not share
// a slot. These ids are not salted MAC hashes.
inline uint8_t rotatingClass(Kind k, uint8_t badges) {
  if (k == DRONE) return 5;
  if (badges & sig::SKIM) return 1;
  if (badges & sig::TRK) return 2;
  if (badges & sig::FLOCK) return 3;
  if (badges & sig::META) return 4;
  if (badges & sig::WATCH) return 6;
  return 0;
}
inline uint32_t rotatingGroupId(Kind k, bool ap, uint8_t badges) {
  return 0xD1A00000u | ((uint32_t)k << 12) | ((uint32_t)(ap ? 1u : 0u) << 8) | rotatingClass(k, badges);
}
inline uint16_t rotatingGroupBearing(Kind k, bool ap, uint8_t badges) {
  const unsigned n = (unsigned)rotatingClass(k, badges) * 50u + (unsigned)k * 17u + (ap ? 8u : 0u);
  return (uint16_t)(n % 360u);
}
inline Cat nextCat(Cat c, int step) { return (Cat)(((int)c + step % (int)CAT_COUNT + (int)CAT_COUNT) % (int)CAT_COUNT); }
const char *catName(Cat c);  // "ALL" / "WIFI" / "BLE" / "RID" / "FLOCK" / "TRK" / "META"
Cat sonarCat();              // current sonar mode (RAM only)
void setSonarCat(Cat c);
// Copy of visible entries in category c, newest first.
int snapshot(Entry *out, int max, Cat c = CAT_ALL);
// Strongest smoothed RSSI among the visible Wi-Fi / BLE entries in category c
// that beepFollows() allows. A visible pinned id wins when it may beep; a
// pinned SKIM contact silences the beep instead of falling through. false
// when nothing matches.
bool beepTarget(Cat c, bool hasPinned, uint32_t pinnedId, int8_t &dbm);
// Simple RAM log: first sighting this boot of a drone or of a tagged device
// (TRK / META / FLOCK). Newest first.
struct LogEvt {
  uint32_t ms;
  uint32_t id;
  int8_t rssi;
  Kind kind;
  uint8_t badges;
  uint8_t maker;
};
constexpr int kLogMax = 24;
int logSnapshot(LogEvt *out, int max);
// Priority banner queue feed (RAM only, drained by the UI refresh loop).
struct BannerEvt {
  uint32_t ms;
  uint32_t id;
  Kind kind;
  uint8_t badges;
  uint8_t maker;
};
constexpr int kBannerRing = 16;
int pollBanners(BannerEvt *out, int max);
// Allow a device that did not fit in the UI queue to be announced on a later sighting.
void deferBanner(uint32_t id);
// True if device id is currently in the visible table (seen within 60 s).
bool isVisible(uint32_t id, uint32_t now);
}
