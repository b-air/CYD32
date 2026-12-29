// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "ui_common.h"
#include <stdio.h>
#include <string.h>
#include "rssi_track.h"
#include "signatures.h"
#include "creature.h"
#include "creature_rules.h"
namespace uic {
const ui::Screen kMenuScr[kMenuN] = {ui::SONAR, ui::COUNTERS, ui::WARDRIVING, ui::CREATURE, ui::BEEP, ui::PRESENCE, ui::UPDATE_CONFIRM};
const char *const kMenuTxt[kMenuN] = {"SONAR", "COUNTERS", "WARDRIVE", "CREATURE", "BEEP", "PRESENCE", "OTA"};
const char *const kViewTxt[V_COUNT] = {"WIFI", "BLE", "RID", "TAGGED", "LOG", "SKIM"};
bool inView(const det::Entry &e, View v) {
  switch (v) {
    case V_WIFI: return det::inCat(e, det::CAT_WIFI);
    case V_BLE: return det::inCat(e, det::CAT_BLE);
    case V_RID: return det::inCat(e, det::CAT_RID);
    case V_TAGGED: return det::isTagged(e);
    default: return false;
  }
}
int petForget() {
  const int k = det::forgetOldest(creature_rules::kPetForget);
  const det::Counts c = det::counts();
  creature::update(c.recent3m, c.unique24h, (uint16_t)c.droneEver, c.seenTraits);
  return k;
}
void toContact(const radar::Style &s, const det::Entry &e, uint32_t now, radar::Contact &c) {
  memset(&c, 0, sizeof c);
  const int sm = det::smoothed(e);
  radar::placeRssi(s, sm, e.bearing, c.dx, c.dy);
  c.kind = e.kind == det::DRONE ? radar::DRONE : e.kind == det::BLE ? radar::BLE : radar::WIFI;
  c.seed = e.id;
  if (sm >= rssi::kCloseDbm) c.flags |= radar::CLOSE;
  if ((uint32_t)(now - e.lastSeen) > 15000) c.flags |= radar::STALE;
  const int rNow = radar::rssiRadius(s, sm);
  for (int t = 0; t < e.trailN && c.tn < radar::kTrailPts; t++) {
    const int r = radar::rssiRadius(s, e.trail[t]);
    if (r - rNow < 3 && rNow - r < 3) continue;  // hidden under the echo anyway
    radar::placeRssi(s, e.trail[t], e.bearing, c.tdx[c.tn], c.tdy[c.tn]);
    c.tn++;
  }
}
// First hex digits of the salted id, so the sonar label matches the start
// of the ID line in DEVICE DETAIL (privacy::idToStr).
void tag2(uint32_t id, char out[3]) { snprintf(out, 3, "%02X", (unsigned)(id >> 24)); }
void tag4(uint32_t id, char out[5]) { snprintf(out, 5, "%04X", (unsigned)(id >> 16)); }
const char *kindName(det::Kind k) { return k == det::DRONE ? "DRONE" : k == det::BLE ? "BLE" : "WIFI"; }
void badgeStr(uint8_t b, char *out, size_t n, bool withRandom) { badgeStrMaker(b, sig::MAKER_NONE, out, n, withRandom); }
void badgeStrMaker(uint8_t b, uint8_t maker, char *out, size_t n, bool withRandom) {
  if (!n) return;
  out[0] = 0;
  const struct { uint8_t bit; const char *t; } tags[6] = {
      {sig::TRK, "TRK"}, {sig::META, "META"}, {sig::FLOCK, "FLOCK"}, {sig::WATCH, "WATCH"}, {sig::SKIM, "SKIM"}, {sig::RANDOM_ADDR, "RND"}};
  for (const auto &t : tags) {
    if (!(b & t.bit) || (t.bit == sig::RANDOM_ADDR && !withRandom)) continue;
    if (out[0]) strncat(out, " ", n - strlen(out) - 1);
    const bool snap = t.bit == sig::META && maker == sig::MAKER_SNAP;
    strncat(out, snap ? "SNAP" : t.t, n - strlen(out) - 1);
  }
  if (b & (sig::TRK | sig::FLOCK)) {
    strncat(out, (b & sig::LOW_CONF) ? " BASSE" : " HAUTE", n - strlen(out) - 1);
  }
}
int rankNotable(const det::Entry *in, int n, det::Entry *out, int max) {
  int k = 0;
  if (!in || !out || max <= 0) return 0;
  for (int i = 0; i < n; i++) {
    if (!det::isNotable(in[i])) continue;
    int pos = k;
    while (pos > 0 && det::smoothed(out[pos - 1]) < det::smoothed(in[i])) pos--;
    if (pos >= max) continue;
    for (int j = (k < max ? k : max - 1); j > pos; j--) out[j] = out[j - 1];
    out[pos] = in[i];
    if (k < max) k++;
  }
  return k;
}
const det::Entry *attentionAt(const det::Entry *ranked, int n, uint32_t now, uint32_t &since, int &idx) {
  if (n <= 0) { idx = 0; since = now; return nullptr; }
  if (idx < 0 || idx >= n) idx = 0;
  if (!since) since = now;
  if (n > 1 && (uint32_t)(now - since) >= 4000) {
    idx = (idx + 1) % n;
    since = now;
  }
  return &ranked[idx];
}
void attentionText(const det::Entry *e, char *out, size_t n) {
  if (!out || !n) return;
  if (!e) { snprintf(out, n, "nothing notable"); return; }
  if (e->kind == det::DRONE) { snprintf(out, n, "RID frame"); return; }
  char tag[5];
  tag4(e->id, tag);
  const char *conf = (e->badges & sig::LOW_CONF) ? "basse" : "haute";
  const char *mk = sig::makerName(e->maker);
  const char *kind = (e->badges & sig::TRK) ? "TRK" : (e->badges & sig::FLOCK) ? "FLOCK" : (mk[0] ? mk : "WATCH");
  snprintf(out, n, "%s %s %s", kind, conf, tag);
}
void mmss(uint32_t ms, char out[8]) {
  const uint32_t s = ms / 1000;
  snprintf(out, 8, "%02lu:%02lu", (unsigned long)((s / 60) % 100), (unsigned long)(s % 60));
}
int nextClockwise(const det::Entry *e, int n, uint32_t cur, bool haveCur) {
  if (n <= 0) return -1;
  int curBrg = -1;
  if (haveCur) for (int i = 0; i < n; i++) if (e[i].id == cur) { curBrg = e[i].bearing * 1000 + (int)(e[i].id % 1000); break; }
  int best = -1, bestKey = 0x7fffffff, first = -1, firstKey = 0x7fffffff;
  for (int i = 0; i < n; i++) {
    const int key = e[i].bearing * 1000 + (int)(e[i].id % 1000);  // ties broken by id
    if (key < firstKey) { firstKey = key; first = i; }
    if (curBrg >= 0 && key > curBrg && key < bestKey) { bestKey = key; best = i; }
  }
  return best >= 0 ? best : first;
}
}
