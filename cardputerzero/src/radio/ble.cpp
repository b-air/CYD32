// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Passive LE advertising reports only. Scan type is 0 (passive): the helper
// never sends a SCAN_REQ and never opens a connection.
#include "radio.hpp"
#include "bearing.h"
#include "privacy.h"
#include <stdio.h>
#include <string.h>
#include "signatures.h"
namespace cz {
namespace {
constexpr uint8_t kHciCommand = 0x01;
constexpr uint8_t kHciEvent = 0x04;
constexpr uint8_t kLeMeta = 0x3E;
constexpr uint8_t kAdvReport = 0x02;
constexpr uint16_t kOpScanParams = 0x200B;
constexpr uint16_t kOpScanEnable = 0x200C;

HciCmd pack(uint16_t opcode, const uint8_t *data, uint8_t plen) {
  HciCmd c;
  c.bytes[0] = kHciCommand;
  c.bytes[1] = (uint8_t)(opcode & 0xff);
  c.bytes[2] = (uint8_t)(opcode >> 8);
  c.bytes[3] = plen;
  for (uint8_t i = 0; i < plen && 4u + i < sizeof c.bytes; i++) c.bytes[4 + i] = data[i];
  c.len = 4u + plen;
  return c;
}

bool spp128(const uint8_t *p) {
  // Bluetooth base UUID for 0x1101, little-endian in the advertisement.
  static const uint8_t k[16] = {0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80,
                                 0x00, 0x10, 0x00, 0x00, 0x01, 0x11, 0x00, 0x00};
  return memcmp(p, k, 16) == 0;
}

void parse_ad(const uint8_t *ad, size_t n, bool addr_random, AdvReport &r) {
  uint16_t uu[8];
  int nu = 0;
  const uint8_t *mfg = nullptr;
  size_t mfg_len = 0;
  char name[32];
  name[0] = 0;
  size_t i = 0;
  while (i + 1 < n) {
    const uint8_t len = ad[i];
    if (len == 0 || i + 1 + len > n) break;
    const uint8_t typ = ad[i + 1];
    const uint8_t *v = ad + i + 2;
    const size_t vl = len - 1;
    if ((typ == 0x02 || typ == 0x03) && vl >= 2) {
      for (size_t u = 0; u + 1 < vl && nu < 8; u += 2) uu[nu++] = (uint16_t)(v[u] | (v[u + 1] << 8));
    } else if ((typ == 0x06 || typ == 0x07) && vl >= 16) {
      for (size_t u = 0; u + 16 <= vl; u += 16)
        if (spp128(v + u)) r.spp = true;
    } else if (typ == 0x16 && vl >= 2) {
      const uint16_t uuid = (uint16_t)(v[0] | (v[1] << 8));
      if (nu < 8) uu[nu++] = uuid;
      if (uuid == 0xFFFA) r.remote_id = true;
    } else if (typ == 0xFF && vl >= 2 && !mfg) {
      mfg = v;
      mfg_len = vl;
    } else if ((typ == 0x08 || typ == 0x09) && vl && !name[0]) {
      const size_t c = vl < sizeof name - 1 ? vl : sizeof name - 1;
      memcpy(name, v, c);
      name[c] = 0;
    }
    i += 1u + len;
  }
  if (name[0]) snprintf(r.name, sizeof r.name, "%s", name);
  for (int u = 0; u < nu; u++)
    if (skim_uuid16(uu[u])) r.spp = true;
  if (!r.remote_id) r.badges = sig::ble(mfg, mfg_len, uu, nu, name[0] ? name : nullptr, r.mac, addr_random, &r.maker);
  if (r.badges & sig::TRK) r.traits |= det::traitBit(det::TRK);
  ble_confidence(mfg, mfg_len, uu, nu, name[0] ? name : nullptr, r.trk_lv, r.flock_lv);
}
}  // namespace

HciCmd le_set_scan_params_passive() {
  // type 0 = passive, interval = window = 0x0060 (37.5 ms), public address, accept all.
  const uint8_t d[] = {0x00, 0x60, 0x00, 0x60, 0x00, 0x00, 0x00};
  return pack(kOpScanParams, d, sizeof d);
}

HciCmd le_set_scan_enable(bool on) {
  const uint8_t d[] = {(uint8_t)(on ? 0x01 : 0x00), 0x00};
  return pack(kOpScanEnable, d, sizeof d);
}

HciCmd hci_reset() {
  // HCI Reset, opcode 0x0C03. Used only after this session brought an adapter up.
  return pack(0x0C03, nullptr, 0);
}

bool parse_le_adv_report(const uint8_t *evt, size_t n, std::vector<AdvReport> &out) {
  out.clear();
  if (n < 5 || evt[0] != kHciEvent || evt[1] != kLeMeta) return false;
  const uint8_t plen = evt[2];
  if ((size_t)plen + 3 > n || plen < 2 || evt[3] != kAdvReport) return false;
  const uint8_t num = evt[4];
  size_t i = 5;
  const size_t end = 3u + plen;
  for (uint8_t r = 0; r < num; r++) {
    if (i + 10 > end) return false;
    AdvReport a;
    const uint8_t addr_type = evt[i + 1];
    // HCI address is little-endian, same reversal as the NimBLE scanner.
    for (int b = 0; b < 6; b++) a.mac[b] = evt[i + 2 + (5 - b)];
    const uint8_t dlen = evt[i + 8];
    if (i + 9u + dlen + 1u > end) return false;
    const uint8_t *data = evt + i + 9;
    a.rssi = (int8_t)evt[i + 9 + dlen];
    parse_ad(data, dlen, addr_type != 0x00, a);
    if (addr_type == 0x01 && (a.mac[0] >> 6) != 3) a.badges |= sig::RANDOM_ADDR;
    out.push_back(a);
    i += 10u + dlen;
  }
  return true;
}

void ingest_adv(const AdvReport &a) {
  uint8_t mac[6];
  memcpy(mac, a.mac, 6);
  const bool rnd = (a.badges & sig::RANDOM_ADDR) != 0 || bearing::isRandomized(a.mac);
  if (rnd) {
    char key[40];
    if (a.remote_id) snprintf(key, sizeof key, "rid");
    else if (a.name[0]) snprintf(key, sizeof key, "ble:%s", a.name);
    else if (a.badges & sig::TRK) snprintf(key, sizeof key, "ble:trk");
    else if (a.badges & sig::FLOCK) snprintf(key, sizeof key, "ble:flock");
    else if (a.badges & sig::META) snprintf(key, sizeof key, "ble:meta");
    else if (a.badges & sig::WATCH) snprintf(key, sizeof key, "ble:watch");
    else snprintf(key, sizeof key, "ble:anon");
    canon_mac(key, a.mac, mac);
  }
  const uint32_t id = privacy::macId(mac);
  if (a.trk_lv == 1) note_trk(id, true);
  else if (a.trk_lv == 2) note_trk(id, false);
  if (a.flock_lv == 1) note_flock(id, true);
  else if (a.flock_lv == 2) note_flock(id, false);
  if (!a.remote_id) {
    const char *why = nullptr;
    if (skim_name(a.name)) why = a.name;
    else if (a.spp) why = "SPP";
    if (why) note_skim(id, a.rssi, why);
  }
  det::report(a.remote_id ? det::DRONE : det::BLE, mac, a.rssi, 0, a.traits, a.badges, a.maker);
}
}  // namespace cz
