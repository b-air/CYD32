// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// CardputerZero display rules that sit in front of the shared detection table.
// No transmit, no inquiry, no monitor mode on the internal radio.
#include "radio.hpp"
#include "signatures.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace cz {
namespace {
struct Group {
  char key[40];
  uint8_t canon[6];
  bool on = false;
};
Group groups[64];

uint32_t probes[96];
int n_probes = 0;

struct Band {
  uint32_t id;
  uint16_t mhz;
  bool on;
};
Band bands[64];

struct Level {
  uint32_t id;
  uint8_t trk;    // 0 none, 1 high, 2 low
  uint8_t flock;
  bool on;
};
Level levels[96];

SkimRow skims[8];
int n_skim = 0;

bool ieq(const char *a, const char *b) {
  if (!a || !b) return false;
  while (*a && *b) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    ++a;
    ++b;
  }
  return *a == 0 && *b == 0;
}

Level *level_slot(uint32_t id, bool create) {
  for (auto &s : levels)
    if (s.on && s.id == id) return &s;
  if (!create) return nullptr;
  for (auto &s : levels)
    if (!s.on) {
      s = Level{};
      s.id = id;
      s.on = true;
      return &s;
    }
  levels[0] = Level{};
  levels[0].id = id;
  levels[0].on = true;
  return &levels[0];
}

int level_of(uint32_t id, bool trk) {
  const Level *s = level_slot(id, false);
  if (!s) return 0;
  return trk ? s->trk : s->flock;
}
}  // namespace

void observe_reset() {
  memset(groups, 0, sizeof groups);
  memset(probes, 0, sizeof probes);
  n_probes = 0;
  memset(bands, 0, sizeof bands);
  memset(levels, 0, sizeof levels);
  memset(skims, 0, sizeof skims);
  n_skim = 0;
}

void canon_mac(const char *key, const uint8_t mac[6], uint8_t out[6]) {
  if (!key || !key[0] || !mac) {
    if (mac) memcpy(out, mac, 6);
    return;
  }
  for (auto &g : groups) {
    if (g.on && strcmp(g.key, key) == 0) {
      memcpy(out, g.canon, 6);
      return;
    }
  }
  Group *slot = nullptr;
  for (auto &g : groups)
    if (!g.on) {
      slot = &g;
      break;
    }
  if (!slot) slot = &groups[0];
  *slot = Group{};
  snprintf(slot->key, sizeof slot->key, "%s", key);
  memcpy(slot->canon, mac, 6);
  slot->on = true;
  memcpy(out, mac, 6);
}

void mark_probe(uint32_t id) {
  for (int i = 0; i < n_probes; i++)
    if (probes[i] == id) return;
  if (n_probes < (int)(sizeof probes / sizeof probes[0])) probes[n_probes++] = id;
  else probes[0] = id;
}

void mark_ap(uint32_t id) {
  int w = 0;
  for (int i = 0; i < n_probes; i++)
    if (probes[i] != id) probes[w++] = probes[i];
  n_probes = w;
}

bool is_probe(uint32_t id) {
  for (int i = 0; i < n_probes; i++)
    if (probes[i] == id) return true;
  return false;
}

void note_band(uint32_t id, uint16_t mhz) {
  if (!mhz) return;
  for (auto &b : bands) {
    if (b.on && b.id == id) {
      b.mhz = mhz;
      return;
    }
  }
  for (auto &b : bands) {
    if (!b.on) {
      b.id = id;
      b.mhz = mhz;
      b.on = true;
      return;
    }
  }
  bands[0].id = id;
  bands[0].mhz = mhz;
  bands[0].on = true;
}

void format_radio(char *out, size_t n, bool dongle_absent, bool six_fail) {
  if (!out || !n) return;
  if (dongle_absent) {
    snprintf(out, n, "dongle absent");
    return;
  }
  int n24 = 0, n5 = 0, n6 = 0;
  for (const auto &b : bands) {
    if (!b.on || !b.mhz) continue;
    if (b.mhz >= 5925) n6++;
    else if (b.mhz >= 5000) n5++;
    else if (b.mhz >= 2400) n24++;
  }
  if (six_fail) snprintf(out, n, "2.4 %d  5 %d  6 no", n24, n5);
  else snprintf(out, n, "2.4 %d  5 %d  6 %d", n24, n5, n6);
}

void note_trk(uint32_t id, bool high) {
  Level *s = level_slot(id, true);
  const uint8_t v = high ? 1 : 2;
  if (s->trk == 1) return;
  s->trk = v;
}

void note_flock(uint32_t id, bool high) {
  Level *s = level_slot(id, true);
  const uint8_t v = high ? 1 : 2;
  if (s->flock == 1) return;
  s->flock = v;
}

int trk_level(uint32_t id) { return level_of(id, true); }
int flock_level(uint32_t id) { return level_of(id, false); }

bool low_conf(uint32_t id, uint8_t badges) {
  bool low = false, high = false;
  if (badges & sig::TRK) {
    const int v = trk_level(id);
    if (v == 2) low = true;
    if (v == 1) high = true;
  }
  if (badges & sig::FLOCK) {
    const int v = flock_level(id);
    if (v == 2) low = true;
    if (v == 1) high = true;
  }
  return low && !high;
}

const char *conf_word(uint32_t id, uint8_t badge_bit) {
  const int v = badge_bit == sig::TRK ? trk_level(id) : flock_level(id);
  return v == 2 ? "low" : "high";
}

void ble_confidence(const uint8_t *mfg, size_t mfg_len, const uint16_t *uuids, int n_uuids,
                    const char *name, int &trk, int &flock) {
  trk = 0;
  flock = 0;
  bool trk_high = false, trk_low = false;
  if (mfg && mfg_len >= 2) {
    const uint16_t company = (uint16_t)(mfg[0] | (mfg[1] << 8));
    const uint8_t fm = sig::findMy(mfg, mfg_len);
    if (fm == sig::TRK) trk_high = true;
    else if (fm & sig::TRK) trk_low = true;
    if (company == 0x09C8) flock = 2;
  }
  const uint16_t high_uu[] = {0xFD5A, 0xFEED, 0xFEEC, 0xFD84, 0xFCB2};
  for (int i = 0; i < n_uuids; i++) {
    for (uint16_t u : high_uu)
      if (uuids[i] == u) trk_high = true;
    if (uuids[i] == 0xFDAE) trk_low = true;
  }
  if (name && name[0]) {
    const size_t n = strlen(name);
    auto starts = [&](const char *p) {
      const size_t m = strlen(p);
      if (n < m) return false;
      for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)name[i]) != tolower((unsigned char)p[i])) return false;
      return true;
    };
    if (starts("flock") || starts("penguin")) flock = 2;
  }
  if (trk_high) trk = 1;
  else if (trk_low) trk = 2;
}

bool skim_name(const char *name) {
  if (!name || !name[0]) return false;
  if (ieq(name, "HC-05") || ieq(name, "linvor") || ieq(name, "BT04-A")) return true;
  if (ieq(name, "RN42")) return true;
  const size_t n = strlen(name);
  if (n < 6 || n > 9) return false;
  if (strncasecmp(name, "RN42-", 5) != 0) return false;
  for (size_t i = 5; i < n; i++)
    if (!isxdigit((unsigned char)name[i])) return false;
  return true;
}

bool skim_uuid16(uint16_t uuid) { return uuid == 0x1101; }

void note_skim(uint32_t id, int8_t rssi, const char *why) {
  if (!why || !why[0]) return;
  for (int i = 0; i < n_skim; i++) {
    if (skims[i].id != id) continue;
    skims[i].rssi = rssi;
    snprintf(skims[i].why, sizeof skims[i].why, "%s", why);
    return;
  }
  if (n_skim < 8) n_skim++;
  for (int i = n_skim - 1; i > 0; i--) skims[i] = skims[i - 1];
  skims[0] = SkimRow{};
  skims[0].id = id;
  skims[0].rssi = rssi;
  snprintf(skims[0].why, sizeof skims[0].why, "%s", why);
}

bool is_skim(uint32_t id) {
  for (int i = 0; i < n_skim; i++)
    if (skims[i].id == id) return true;
  return false;
}

int skim_snapshot(SkimRow *out, int max) {
  int n = 0;
  for (int i = 0; i < n_skim && n < max; i++) out[n++] = skims[i];
  return n;
}

const char *skim_caveat() { return "worth a look, not proof"; }

bool attention_line(char *out, size_t n, const det::Entry *e, int count) {
  if (!out || !n) return false;
  const det::Entry *best = nullptr;
  int best_rssi = -200;
  for (int i = 0; i < count; i++) {
    const bool rid = e[i].kind == det::DRONE;
    const bool trk = (e[i].badges & sig::TRK) != 0;
    const bool flock = (e[i].badges & sig::FLOCK) != 0;
    if (!rid && !trk && !flock) continue;
    const int sm = det::smoothed(e[i]);
    if (!best || sm > best_rssi) {
      best = &e[i];
      best_rssi = sm;
    }
  }
  if (!best) {
    snprintf(out, n, "nothing notable");
    return false;
  }
  if (best->kind == det::DRONE) {
    snprintf(out, n, "RID  RID frame");
    return true;
  }
  const bool trk = (best->badges & sig::TRK) != 0;
  char tag[5];
  snprintf(tag, sizeof tag, "%04X", (unsigned)(best->id >> 16));
  snprintf(out, n, "%s %s %s %d", trk ? "TRK" : "FLOCK", conf_word(best->id, trk ? sig::TRK : sig::FLOCK), tag,
           best_rssi);
  return true;
}

void filter_press(FilterGesture &g, int dir, uint32_t now) {
  const bool second = dir > 0 && g.seen && (uint32_t)(now - g.last_ms) < kSecondPressMs;
  g.last_ms = now;
  g.seen = true;
  if (second) {
    g.ext = g.ext <= 0 ? 1 : (g.ext >= 3 ? 1 : g.ext + 1);
    if (g.ext == 1) g.mode = det::CAT_TRK;
    else if (g.ext == 2) g.mode = det::CAT_META;
    return;
  }
  g.ext = 0;
  int i = 0;
  for (; i < kShortN; i++)
    if (kShortCat[i] == g.mode) break;
  if (i == kShortN) {
    g.mode = dir > 0 ? kShortCat[0] : kShortCat[kShortN - 1];
    return;
  }
  g.mode = kShortCat[(i + (dir < 0 ? -1 : 1) + kShortN) % kShortN];
}
}  // namespace cz
