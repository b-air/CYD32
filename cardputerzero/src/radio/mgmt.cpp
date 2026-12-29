// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Userspace twin of the ESP32 management filter (src/scanner.cpp): radiotap +
// 802.11, then beacons, probe responses, probe requests and Remote ID NAN action frames only. Data, control
// and other management subtypes are dropped. Nothing here transmits.
#include "radio.hpp"
#include "bearing.h"
#include "privacy.h"
#include "signatures.h"
#include "remote_id_nan.h"
#include <stdio.h>
#include <string.h>
namespace cz {
namespace {
uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

bool has_remote_id(const uint8_t *ies, int len) {
  int p = 0;
  while (p + 2 <= len) {
    const uint8_t id = ies[p], l = ies[p + 1];
    if (p + 2 + l > len) break;
    if (id == 221 && l >= 4 && ies[p + 2] == 0xFA && ies[p + 3] == 0x0B && ies[p + 4] == 0xBC && ies[p + 5] == 0x0D) return true;
    p += 2 + l;
  }
  return false;
}

uint8_t classify_ies(const uint8_t *ies, int len, uint16_t cap, bool ap) {
  uint8_t bits = 0;
  bool hidden = false, has_rsn = false, has_wpa = false, hot = false;
  int p = 0;
  while (p + 2 <= len) {
    const uint8_t id = ies[p], l = ies[p + 1];
    if (p + 2 + l > len) break;
    const uint8_t *d = ies + p + 2;
    if (id == 0 && l == 0) hidden = true;
    else if (id == 48) has_rsn = true;
    else if (id == 107) hot = true;
    else if (id == 221 && l >= 3) {
      if (d[0] == 0x00 && d[1] == 0x50 && d[2] == 0xF2 && l >= 4 && d[3] == 0x01) has_wpa = true;
      if (d[0] == 0x50 && d[1] == 0x6F && d[2] == 0x9A) hot = true;
      if (d[0] == 0x00 && d[1] == 0x17 && d[2] == 0xF2) hot = true;
    } else if (id == 255 && l >= 1) {
      const uint8_t ext = d[0];
      if (ext == 35 || ext == 36) bits |= det::traitBit(det::WIFI6);
      if (ext == 106 || ext == 107 || ext == 108) bits |= det::traitBit(det::WIFI7);
    }
    p += 2 + l;
  }
  if (ap) {
    bits |= det::traitBit(det::AP);
    if (hot || hidden) bits |= det::traitBit(det::HOT);
    if (!(cap & 0x0010) && !has_rsn && !has_wpa) bits |= det::traitBit(det::OPEN);
  }
  return bits;
}

uint8_t band_bit(uint16_t mhz) {
  if (mhz >= 2400 && mhz < 2500) return det::traitBit(det::G24);
  if (mhz >= 5000 && mhz < 5925) return det::traitBit(det::G5);
  return 0;  // 6 GHz has no trait bit in the shared table
}

uint8_t channel_of(uint16_t mhz) {
  if (mhz == 2484) return 14;
  if (mhz >= 2412 && mhz <= 2472) return (uint8_t)((mhz - 2407) / 5);
  if (mhz >= 5000 && mhz < 5925) return (uint8_t)((mhz - 5000) / 5);
  if (mhz >= 5955 && mhz < 7120) return (uint8_t)((mhz - 5950) / 5);
  return 0;
}

struct RadioMeta {
  uint16_t mhz = 0;
  int8_t rssi = 0;
  bool fcs = false;
  size_t skip = 0;
};

bool radiotap(const uint8_t *p, size_t n, RadioMeta &m) {
  if (n < 8 || p[0] != 0) return false;
  const uint16_t it_len = rd16(p + 2);
  if (it_len < 8 || it_len > n) return false;
  const uint32_t first = rd32(p + 4);
  size_t data = 8;
  uint32_t w = first;
  while (w & 0x80000000u) {
    if (data + 4 > it_len) return false;
    w = rd32(p + data);
    data += 4;
  }
  size_t off = data;
  auto align = [&](size_t a) { off = (off + a - 1) & ~(a - 1); };
  if (first & (1u << 0)) { align(8); off += 8; }                  // TSFT
  if (first & (1u << 1)) {                                        // FLAGS
    if (off < it_len && (p[off] & 0x10)) m.fcs = true;
    off += 1;
  }
  if (first & (1u << 2)) off += 1;                                // RATE
  if (first & (1u << 3)) {                                        // CHANNEL
    align(2);
    if (off + 2 <= it_len) m.mhz = rd16(p + off);
    off += 4;
  }
  if (first & (1u << 4)) { align(2); off += 2; }                  // FHSS
  if (first & (1u << 5)) {                                        // DBM_ANTSIGNAL
    if (off < it_len) m.rssi = (int8_t)p[off];
  }
  m.skip = it_len;
  return true;
}

void take_ssid(const uint8_t *ies, int len, const uint8_t *&ssid, int &ssid_len) {
  ssid = nullptr;
  ssid_len = 0;
  if (len >= 2 && ies[0] == 0 && ies[1] <= 32 && 2 + ies[1] <= len) {
    ssid = ies + 2;
    ssid_len = ies[1];
  }
}
void copy_ssid(char *dst, int cap, const uint8_t *p, int n) {
  if (!dst || cap < 2) return;
  dst[0] = 0;
  if (!p || n <= 0) return;
  int w = 0;
  for (int i = 0; i < n && w + 1 < cap; i++) {
    const unsigned char c = p[i];
    if (c < 32 || c > 126) continue;
    dst[w++] = (char)c;
  }
  while (w > 0 && dst[w - 1] == ' ') w--;
  dst[w] = 0;
  int b = 0;
  while (dst[b] == ' ') b++;
  if (b > 0) memmove(dst, dst + b, (size_t)(w - b + 1));
}
struct MacName { uint8_t mac[6]; char name[33]; bool on; };
MacName mac_names[32];
int mac_name_i = 0;
void remember_mac_name(const uint8_t mac[6], const char *name) {
  if (!mac || !name || !name[0]) return;
  for (auto &s : mac_names) {
    if (!s.on || memcmp(s.mac, mac, 6) != 0) continue;
    snprintf(s.name, sizeof s.name, "%s", name);
    return;
  }
  auto &s = mac_names[mac_name_i++ % 32];
  memcpy(s.mac, mac, 6);
  snprintf(s.name, sizeof s.name, "%s", name);
  s.on = true;
}
const char *mac_name_of(const uint8_t mac[6]) {
  for (const auto &s : mac_names)
    if (s.on && memcmp(s.mac, mac, 6) == 0 && s.name[0]) return s.name;
  return "";
}
}  // namespace

bool parse_monitor_frame(const uint8_t *p, size_t n, RxFrame &out) {
  out = RxFrame{};
  RadioMeta meta;
  if (!radiotap(p, n, meta)) return false;
  out.ok = true;
  out.mhz = meta.mhz;
  out.rssi = meta.rssi;
  out.fcs = meta.fcs;
  out.channel = channel_of(meta.mhz);
  const uint8_t *f = p + meta.skip;
  size_t len = n - meta.skip;
  if (meta.fcs) {
    if (len < 4) return true;
    len -= 4;
  }
  if (len < 24) return true;
  const uint8_t fc0 = f[0];
  const uint8_t type = (fc0 >> 2) & 0x03;
  const uint8_t subtype = (fc0 >> 4) & 0x0f;
  if (type != 0) return true;  // not management
  const uint8_t *mac = f + 10;
  memcpy(out.mac, mac, 6);
  const uint8_t band = band_bit(meta.mhz);
  if (subtype == 8 || subtype == 5) {
    const int ie_len = (int)len > 36 ? (int)len - 36 : 0;
    const bool rid = subtype == 8 && ie_len > 0 && has_remote_id(f + 36, ie_len);
    uint16_t cap = 0;
    if (len >= 36) cap = rd16(f + 34);
    uint8_t traits = band;
    if (!rid && ie_len > 0) traits |= classify_ies(f + 36, ie_len, cap, true);
    const uint8_t *ssid = nullptr;
    int ssid_len = 0;
    if (ie_len > 0) take_ssid(f + 36, ie_len, ssid, ssid_len);
    char nm[33];
    copy_ssid(nm, (int)sizeof nm, ssid, ssid_len);
    if (nm[0]) remember_mac_name(mac, nm);
    uint8_t maker = sig::MAKER_NONE;
    uint8_t badges = sig::wifi(mac, ssid, ssid_len, &maker);
    if (bearing::isRandomized(mac)) badges |= sig::RANDOM_ADDR;
    out.accepted = true;
    out.kind = rid ? det::DRONE : det::WIFI;
    out.traits = traits;
    out.badges = badges;
    out.maker = maker;
  } else if (subtype == 13) {  // action frame: NAN Service Discovery (Remote ID) only
    // len already excludes the FCS when radiotap says it is present.
    const int body_len = (int)len > 24 ? (int)len - 24 : 0;
    if (hasRemoteIdNanAction(f + 24, body_len)) {
      uint8_t maker = sig::MAKER_NONE;
      uint8_t badges = sig::wifi(mac, nullptr, 0, &maker);
      if (bearing::isRandomized(mac)) badges |= sig::RANDOM_ADDR;
      out.accepted = true;
      out.kind = det::DRONE;
      out.traits = band;
      out.badges = badges;
      out.maker = maker;
    }
    // Other action frames stay unaccepted (node-link frames are handled apart).
  } else if (subtype == 4) {
    const int ie_len = (int)len > 24 ? (int)len - 24 : 0;
    uint8_t traits = band;
    const uint8_t *ssid = nullptr;
    int ssid_len = 0;
    if (ie_len > 0) take_ssid(f + 24, ie_len, ssid, ssid_len);
    char nm[33];
    copy_ssid(nm, (int)sizeof nm, ssid, ssid_len);
    if (nm[0]) remember_mac_name(mac, nm);
    if (ie_len > 0) traits |= classify_ies(f + 24, ie_len, 0, false);
    uint8_t maker = sig::MAKER_NONE;
    uint8_t badges = sig::wifi(mac, ssid, ssid_len, &maker);
    if (bearing::isRandomized(mac)) badges |= sig::RANDOM_ADDR;
    out.accepted = true;
    out.kind = det::WIFI;
    out.traits = traits;
    out.badges = badges;
    out.maker = maker;
  }
  return true;
}

namespace {
struct Note { uint32_t id; uint16_t mhz; char name[33]; };
Note notes[128];
int note_i = 0;
}  // namespace

void ingest_bss(const uint8_t mac[6], int8_t rssi, uint16_t mhz) {
  uint8_t ch = 0;
  if (mhz == 2484) ch = 14;
  else if (mhz >= 2412 && mhz <= 2472) ch = (uint8_t)((mhz - 2407) / 5);
  else if (mhz >= 5000 && mhz < 5925) ch = (uint8_t)((mhz - 5000) / 5);
  else if (mhz >= 5955 && mhz < 7120) ch = (uint8_t)((mhz - 5950) / 5);
  uint8_t traits = det::traitBit(det::AP);
  if (mhz >= 2400 && mhz < 2500) traits |= det::traitBit(det::G24);
  else if (mhz >= 5000 && mhz < 5925) traits |= det::traitBit(det::G5);
  const char *known = mac_name_of(mac);
  const uint8_t *named = known && known[0] ? (const uint8_t *)known : nullptr;
  uint8_t maker = sig::MAKER_NONE;
  uint8_t badges = sig::wifi(mac, named, named ? (int)strlen(known) : 0, &maker);
  if (bearing::isRandomized(mac)) badges |= sig::RANDOM_ADDR;
  RxFrame f{};
  f.accepted = true;
  f.kind = det::WIFI;
  f.maker = maker;
  memcpy(f.mac, mac, 6);
  f.rssi = rssi;
  f.channel = ch;
  f.mhz = mhz;
  f.traits = traits;
  f.badges = badges;
  ingest_frame(f);
}

void remember_note(uint32_t id, uint16_t mhz, const char *name) {
  Note n{};
  n.id = id;
  n.mhz = mhz;
  if (name && name[0]) snprintf(n.name, sizeof n.name, "%s", name);
  notes[note_i++ % 128] = n;
}

void ingest_frame(const RxFrame &f) {
  if (!f.accepted) return;
  const bool ap = (f.traits & det::traitBit(det::AP)) != 0;
  const bool probe = f.kind == det::WIFI && !ap;
  const bool rnd = (f.badges & sig::RANDOM_ADDR) != 0 || bearing::isRandomized(f.mac);
  const char *nm = mac_name_of(f.mac);
  uint8_t mac[6];
  memcpy(mac, f.mac, 6);
  if (rnd) {
    char key[40];
    if (probe) snprintf(key, sizeof key, "cli");
    else if (f.kind == det::DRONE) snprintf(key, sizeof key, "rid");
    else if (ap && nm && nm[0]) snprintf(key, sizeof key, "ap:%s", nm);
    else if (ap) snprintf(key, sizeof key, "ap:hidden:%u", f.channel);
    else key[0] = 0;
    if (key[0]) canon_mac(key, f.mac, mac);
  }
  const uint32_t raw = privacy::macId(f.mac);
  const uint32_t id = privacy::macId(mac);
  remember_note(raw, f.mhz, nm);
  if (id != raw) remember_note(id, f.mhz, nm);
  if (probe) mark_probe(id);
  else if (ap) {
    mark_ap(id);
    note_band(id, f.mhz);
  }
  if ((f.badges & sig::FLOCK) && f.kind != det::BLE) note_flock(id, true);
  det::report(f.kind, mac, f.rssi, f.channel, f.traits, f.badges, f.maker);
}

void ingest_named(const uint8_t mac[6], int8_t rssi, uint16_t mhz, const char *name) {
  if (name && name[0]) remember_mac_name(mac, name);
  ingest_bss(mac, rssi, mhz);
}

const char *lookup_ssid(uint32_t id) {
  for (int k = 0; k < 128; k++) {
    const int i = (note_i - 1 - k + 256) % 128;
    if (notes[i].id == id && notes[i].name[0]) return notes[i].name;
  }
  return "";
}

uint16_t lookup_mhz(uint32_t id) {
  for (const auto &n : notes)
    if (n.id == id && n.mhz) return n.mhz;
  return 0;
}
}  // namespace cz

namespace cz {
namespace {
struct NodeSeen {
  int16_t avg_x4 = 0;  // smoothed RSSI, quarter dB
  uint32_t last_ms = 0;
  bool on = false;
};
NodeSeen node_seen[kMaxNodeMacs];
int node_count = 0;
int hexv(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
bool mac_token(const std::string &t, uint8_t mac[6]) {
  if (t.size() != 17) return false;
  for (int i = 0; i < 6; i++) {
    const int hi = hexv(t[i * 3]), lo = hexv(t[i * 3 + 1]);
    if (hi < 0 || lo < 0) return false;
    if (i < 5 && t[i * 3 + 2] != ':') return false;
    mac[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}
}  // namespace

bool parse_node_list(const std::string &text, NodeList &out) {
  out = NodeList{};
  std::string tok;
  bool comment = false;
  auto flush = [&]() -> bool {
    if (tok.empty()) return true;
    if (out.n >= kMaxNodeMacs || !mac_token(tok, out.mac[out.n])) return false;
    out.n++;
    tok.clear();
    return true;
  };
  for (char c : text) {
    if (c == '\n') comment = false;
    if (comment) continue;
    if (c == '#') { if (!flush()) return false; comment = true; continue; }
    if (c == ' ' || c == ',' || c == '\n' || c == '\r' || c == '\t') {
      if (!flush()) return false;
      continue;
    }
    if (tok.size() > 17) return false;
    tok += c;
  }
  return flush();
}

std::string node_list_cmd(const NodeList &l) {
  std::string s = "NODES ";
  char b[18];
  for (int i = 0; i < l.n && i < kMaxNodeMacs; i++) {
    snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", l.mac[i][0], l.mac[i][1], l.mac[i][2], l.mac[i][3], l.mac[i][4],
             l.mac[i][5]);
    if (i) s += ",";
    s += b;
  }
  return s;
}

int match_node_frame(const uint8_t *p, size_t n, const NodeList &l, int8_t &rssi, uint16_t &mhz) {
  if (l.n <= 0) return -1;
  RadioMeta meta;
  if (!radiotap(p, n, meta)) return -1;
  size_t len = n - meta.skip;
  if (meta.fcs) {
    if (len < 4) return -1;
    len -= 4;
  }
  if (len < 24) return -1;
  const uint8_t *f = p + meta.skip;
  if ((f[0] & 0xFC) != 0xD0) return -1;  // management / action only
  // Whitelist first: the sender address decides before anything else is read.
  int idx = -1;
  for (int i = 0; i < l.n && i < kMaxNodeMacs; i++)
    if (memcmp(f + 10, l.mac[i], 6) == 0) idx = i;
  if (idx < 0) return -1;
  rssi = meta.rssi;
  mhz = meta.mhz;
  return idx;
}

void node_rssi_reset() {
  for (auto &s : node_seen) s = NodeSeen{};
  node_count = 0;
}

void node_rssi_note(int idx, int8_t rssi, uint32_t now_ms) {
  if (idx < 0 || idx >= kMaxNodeMacs) return;
  if (idx + 1 > node_count) node_count = idx + 1;
  NodeSeen &s = node_seen[idx];
  const bool fresh = !s.on || (uint32_t)(now_ms - s.last_ms) > 3000;
  s.avg_x4 = fresh ? (int16_t)(rssi * 4) : (int16_t)((s.avg_x4 * 3 + rssi * 4) / 4);
  s.last_ms = now_ms;
  s.on = true;
}

bool node_rssi_line(char *out, size_t n, uint32_t now_ms) {
  if (!out || n < 2) return false;
  out[0] = 0;
  if (node_count <= 0) return false;
  size_t w = 0;
  for (int i = 0; i < node_count && w + 1 < n; i++) {
    const NodeSeen &s = node_seen[i];
    int r;
    if (s.on && (uint32_t)(now_ms - s.last_ms) <= 3000)
      r = snprintf(out + w, n - w, "%sN%d %d", i ? " " : "", i + 1, s.avg_x4 / 4);
    else
      r = snprintf(out + w, n - w, "%sN%d --", i ? " " : "", i + 1);
    if (r < 0) break;
    w += (size_t)r;
  }
  return true;
}
}  // namespace cz
