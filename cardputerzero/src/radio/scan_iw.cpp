// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Parses `iw dev IF scan passive` text. The caller must already have refused
// any interface that is not the built-in brcmfmac chip.
#include "radio.hpp"
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
namespace cz {
namespace {
int hexb(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
bool mac_at(const std::string &s, size_t i, uint8_t mac[6]) {
  if (i + 17 > s.size()) return false;
  for (int b = 0; b < 6; b++) {
    const int hi = hexb(s[i + b * 3]), lo = hexb(s[i + b * 3 + 1]);
    if (hi < 0 || lo < 0) return false;
    if (b < 5 && s[i + b * 3 + 2] != ':') return false;
    mac[b] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}
}  // namespace

int parse_iw_scan(const std::string &text, std::vector<Bss> &out) {
  out.clear();
  Bss cur{};
  bool have = false, got_sig = false, got_freq = false;
  auto flush = [&]() {
    if (have && got_sig && got_freq) out.push_back(cur);
    have = got_sig = got_freq = false;
    cur = Bss{};
  };
  size_t i = 0;
  while (i < text.size()) {
    size_t e = text.find('\n', i);
    if (e == std::string::npos) e = text.size();
    std::string line = text.substr(i, e - i);
    i = e + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    size_t bss = line.find("BSS ");
    if (bss != std::string::npos) {
      flush();
      uint8_t mac[6];
      if (mac_at(line, bss + 4, mac)) {
        memcpy(cur.mac, mac, 6);
        have = true;
      }
      continue;
    }
    if (!have) continue;
    const auto sig = line.find("signal:");
    if (sig != std::string::npos) {
      const double db = std::atof(line.c_str() + sig + 7);
      if (db < -120) cur.rssi = -120;
      else if (db > 0) cur.rssi = 0;
      else cur.rssi = (int8_t)db;
      got_sig = true;
      continue;
    }
    const auto freq = line.find("freq:");
    if (freq != std::string::npos) {
      const int mhz = std::atoi(line.c_str() + freq + 5);
      if (mhz > 0 && mhz < 8000) {
        cur.mhz = (uint16_t)mhz;
        got_freq = true;
      }
    }
  }
  flush();
  return (int)out.size();
}
}  // namespace cz
