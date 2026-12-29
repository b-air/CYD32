// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "detections.h"
#include "bearing.h"
#include "big_alloc.h"
#include "creature_rules.h"
#include "cyd32_creature.h"
#include "privacy.h"
#include "recent_window.h"
#include "rssi_track.h"
#include "signatures.h"
#include "priority_banner.h"
#include <Arduino.h>
#include <stdlib.h>
#include <string.h>
#include <new>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
namespace {
// Heap, allocated once in begin() (fixed size, never freed): keeps the CYD
// static DRAM segment under its limit. On the StopWatch these tables live in
// PSRAM (cyd32_big_alloc) so internal RAM stays free for the Wi-Fi driver.
det::Entry *table = nullptr;
int used = 0;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
constexpr uint32_t kVisibleMs = 60000;
constexpr uint32_t kDedupMs = (uint32_t)CYD32_DEDUP_WINDOW_S * 1000u;
constexpr int kUniqueMax = 384;
struct __attribute__((packed)) UEntry {
  uint32_t id;
  uint32_t born;
  uint8_t flags;
};
constexpr uint8_t kFlagDrone = 1, kFlagLogged = 2, kFlagBannered = 4;
UEntry *uniq = nullptr;
int nUniq = 0;
uint8_t seenTraits = 0;
// Creature window: distinct salted ids seen in the last 3 minutes. 192 x 8 B,
// heap (allocated once in begin()). 192 > 120 (the size-4 threshold), so
// saturation never hides growth.
RecentWindow<192> *recent = nullptr;
det::LogEvt logBuf[det::kLogMax];
int logHead = 0, logN = 0;
det::BannerEvt banBuf[det::kBannerRing];
int banHead = 0, banTail = 0, banN = 0;
det::Cat sonarMode = det::CAT_ALL;

void compactLocked(uint32_t now) {
  if (!uniq) { nUniq = 0; return; }
  int w = 0;
  for (int i = 0; i < nUniq; i++) {
    if ((uint32_t)(now - uniq[i].born) < kDedupMs) {
      if (w != i) uniq[w] = uniq[i];
      w++;
    }
  }
  nUniq = w;
}
int findUniqueLocked(uint32_t id) {
  for (int i = 0; i < nUniq; i++) if (uniq[i].id == id) return i;
  return -1;
}
// Returns the slot of id in the 24 h table (-1 without a table).
int rememberLocked(uint32_t id, uint32_t now, bool drone) {
  if (!uniq) return -1;
  compactLocked(now);
  const int existing = findUniqueLocked(id);
  if (existing >= 0) {
    if (drone) uniq[existing].flags |= kFlagDrone;
    uniq[existing].born = now;  // sliding 24 h window while the device stays visible
    return existing;
  }
  int slot;
  if (nUniq < kUniqueMax) {
    slot = nUniq++;
  } else {
    slot = 0;
    for (int i = 1; i < nUniq; i++) if (uniq[i].born < uniq[slot].born) slot = i;
  }
  uniq[slot].id = id;
  uniq[slot].born = now;
  uniq[slot].flags = drone ? kFlagDrone : 0;
  return slot;
}
uint16_t droneCountLocked() {
  uint16_t n = 0;
  for (int i = 0; i < nUniq; i++) if (uniq[i].flags & kFlagDrone) n++;
  return n;
}
void logLocked(const det::Entry &e, uint32_t now) {
  det::LogEvt &l = logBuf[logHead];
  l.ms = now; l.id = e.id; l.rssi = e.rssi; l.kind = e.kind; l.badges = e.badges; l.maker = e.maker;
  logHead = (logHead + 1) % det::kLogMax;
  if (logN < det::kLogMax) logN++;
}
bool pushBannerLocked(const det::Entry &e, uint32_t now) {
  // Keep the queued events. A device that does not fit stays unannounced and
  // is retried when it is heard again.
  if (banN == det::kBannerRing) return false;
  det::BannerEvt &b = banBuf[banTail];
  b.ms = now; b.id = e.id; b.kind = e.kind; b.badges = e.badges; b.maker = e.maker;
  banTail = (banTail + 1) % det::kBannerRing;
  banN++;
  return true;
}
}  // namespace
namespace det {
int8_t smoothed(const Entry &e) { return rssi::fromQ4(e.rssiQ4); }
void begin() {
  used = 0; nUniq = 0; seenTraits = 0; logHead = logN = 0; banHead = banTail = banN = 0;
  sonarMode = CAT_ALL;
  if (!uniq) uniq = (UEntry *)cyd32_big_alloc(sizeof(UEntry) * kUniqueMax);
  if (!table) table = (Entry *)cyd32_big_alloc(sizeof(Entry) * kMax);
  if (!recent) {
    void *m = cyd32_big_alloc(sizeof(RecentWindow<192>));
    if (m) recent = new (m) RecentWindow<192>();
  }
  if (recent) recent->clear();
}
void report(Kind k, const uint8_t mac[6], int8_t dbm, uint8_t ch, uint8_t traits, uint8_t badges, uint8_t maker) {
  // A rotating address does not become its own device. The group id and the
  // angle are fixed for (kind, access-point, badge class), so the creature
  // window and the blip stay put when the address changes. The address itself
  // is not kept. A globally unique address still uses the salted id and the
  // indicative bearing.
  const bool ap = (traits & traitBit(AP)) != 0;
  const bool rnd = (badges & sig::RANDOM_ADDR) != 0;
  const uint32_t id = rnd ? rotatingGroupId(k, ap, badges) : privacy::macId(mac);
  const uint16_t brg = rnd ? rotatingGroupBearing(k, ap, badges) : bearing::fromMac(mac);
  const uint32_t now = millis();
  if (!table || !recent) return;  // begin() not called or out of memory at boot
  portENTER_CRITICAL(&mux);
  seenTraits |= traits;
  int slot = -1, oldest = 0;
  for (int i = 0; i < used; i++) {
    if (table[i].id == id && table[i].kind == k) { slot = i; break; }
    if (table[i].lastSeen < table[oldest].lastSeen) oldest = i;
  }
  Entry &e = table[slot < 0 ? (used < kMax ? used++ : oldest) : slot];
  const bool fresh = slot < 0 || (uint32_t)(now - e.lastSeen) > rssi::kResetMs;
  if (slot < 0) {
    memset(&e, 0, sizeof e);
    e.id = id; e.kind = k;
  }
  e.bearing = brg;
  const bool hadHigh = (e.badges & kTagBits) != 0 && (e.badges & sig::LOW_CONF) == 0;
  const bool newHigh = (badges & kTagBits) != 0 && (badges & sig::LOW_CONF) == 0;
  e.badges |= badges;
  if (hadHigh || newHigh) e.badges &= (uint8_t)~sig::LOW_CONF;
  if (e.maker == sig::MAKER_PLAUD && newHigh && maker != sig::MAKER_PLAUD) {
    // Separate reliable evidence replaces the unconfirmed PLAUD hint.
    e.maker = maker;
  } else if (maker == sig::MAKER_PLAUD && hadHigh) {
    // A later PLAUD hint does not hide reliable evidence already received.
  } else if (maker != sig::MAKER_NONE && (e.maker == sig::MAKER_NONE || newHigh)) {
    e.maker = maker;
  }
  e.traits |= traits;
  e.rssiQ4 = rssi::emaStep(e.rssiQ4, fresh, dbm);
  if (fresh) { e.trailN = 0; e.trailMs = now; }
  else if ((uint32_t)(now - e.trailMs) >= rssi::kTrailMs) {
    // Trail: the previous smoothed positions, sampled every kTrailMs.
    for (int i = kTrail - 1; i > 0; i--) e.trail[i] = e.trail[i - 1];
    e.trail[0] = rssi::fromQ4(e.rssiQ4);
    if (e.trailN < kTrail) e.trailN++;
    e.trailMs = now;
  }
  e.rssi = dbm; e.channel = ch; e.lastSeen = now;
  const int u = rememberLocked(id, now, k == DRONE);
  recent->add(id, now);
  const uint8_t tags = e.badges & kTagBits;
  const bool skim = (e.badges & sig::SKIM) != 0;
  if (u >= 0 && (k == DRONE || tags || skim) && !(uniq[u].flags & kFlagLogged)) {
    uniq[u].flags |= kFlagLogged;
    logLocked(e, now);
  }
  if (u >= 0 && banner::isEligible(e) && !(uniq[u].flags & kFlagBannered)) {
    if (pushBannerLocked(e, now)) uniq[u].flags |= kFlagBannered;
  }
  portEXIT_CRITICAL(&mux);
}
Counts counts() {
  Counts c;
  memset(&c, 0, sizeof c);
  const uint32_t now = millis();
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < used; i++) {
    const Entry &e = table[i];
    if (now - e.lastSeen > kVisibleMs) continue;
    if (isAccessPoint(e)) c.wifi++;
    else if (e.kind == BLE) c.ble++;
    else if (e.kind == DRONE) c.drone++;
    if (e.badges & sig::TRK) c.trk++;
    if (e.badges & sig::META) c.meta++;
    if (e.badges & sig::FLOCK) c.flock++;
  }
  compactLocked(now);
  c.unique24h = (uint16_t)nUniq;
  c.droneEver = droneCountLocked();
  c.recent3m = recent ? (uint16_t)recent->count(now, creature_rules::kWindowMs) : 0;
  c.seenTraits = seenTraits;
  portEXIT_CRITICAL(&mux);
  return c;
}
int recentCount() {
  const uint32_t now = millis();
  portENTER_CRITICAL(&mux);
  const int n = recent ? recent->count(now, creature_rules::kWindowMs) : 0;
  portEXIT_CRITICAL(&mux);
  return n;
}
int forgetOldest(int n) {
  const uint32_t now = millis();
  portENTER_CRITICAL(&mux);
  const int k = recent ? recent->evictOldest(n, now, creature_rules::kWindowMs) : 0;
  portEXIT_CRITICAL(&mux);
  return k;
}
const char *catName(Cat c) {
  static const char *const kName[CAT_COUNT] = {"ALL", "WIFI", "BLE", "RID", "FLOCK", "TRK", "META"};
  return c < CAT_COUNT ? kName[c] : "?";
}
Cat sonarCat() { return sonarMode; }
void setSonarCat(Cat c) { sonarMode = c < CAT_COUNT ? c : CAT_ALL; }
int snapshot(Entry *out, int max, Cat c) {
  const uint32_t now = millis();
  int n = 0;
  if (!table) return 0;
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < used && n < max; i++)
    if (now - table[i].lastSeen <= kVisibleMs && inCat(table[i], c)) out[n++] = table[i];
  portEXIT_CRITICAL(&mux);
  // newest first (insertion sort, n <= kMax)
  for (int i = 1; i < n; i++) { Entry e = out[i]; int j = i - 1;
    while (j >= 0 && out[j].lastSeen < e.lastSeen) { out[j + 1] = out[j]; j--; } out[j + 1] = e; }
  return n;
}
bool beepTarget(Cat c, bool hasPinned, uint32_t pinnedId, int8_t &dbm) {
  const uint32_t now = millis();
  bool found = false, pinnedSeen = false;
  int best = -128;
  if (!table) return false;
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < used; i++) {
    const Entry &e = table[i];
    if (now - e.lastSeen > kVisibleMs || !inCat(e, c)) continue;
    const int sm = smoothed(e);
    if (hasPinned && e.id == pinnedId) {
      pinnedSeen = true;
      if (beepFollows(e, true)) { best = sm; found = true; }
      break;  // a pinned SKIM contact does not fall through to another device
    }
    if (!beepFollows(e, false)) continue;
    if (!found || sm > best) { best = sm; found = true; }
  }
  portEXIT_CRITICAL(&mux);
  if (pinnedSeen && !found) return false;
  dbm = (int8_t)best;
  return found;
}
int logSnapshot(LogEvt *out, int max) {
  int n = 0;
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < logN && n < max; i++) out[n++] = logBuf[(logHead - 1 - i + kLogMax) % kLogMax];
  portEXIT_CRITICAL(&mux);
  return n;
}
int pollBanners(BannerEvt *out, int max) {
  int n = 0;
  if (!out || max <= 0) return 0;
  portENTER_CRITICAL(&mux);
  while (banN > 0 && n < max) {
    out[n++] = banBuf[banHead];
    banHead = (banHead + 1) % det::kBannerRing;
    banN--;
  }
  portEXIT_CRITICAL(&mux);
  return n;
}
void deferBanner(uint32_t id) {
  portENTER_CRITICAL(&mux);
  const int u = findUniqueLocked(id);
  if (u >= 0) uniq[u].flags &= (uint8_t)~kFlagBannered;
  portEXIT_CRITICAL(&mux);
}
bool isVisible(uint32_t id, uint32_t now) {
  if (!table) return false;
  bool vis = false;
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < used; i++) {
    if (table[i].id == id && (uint32_t)(now - table[i].lastSeen) <= kVisibleMs) {
      vis = true;
      break;
    }
  }
  portEXIT_CRITICAL(&mux);
  return vis;
}
}
