// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Parses `iw dev IF scan passive` text. The caller must already have refused
// any interface that is not the built-in brcmfmac chip.
#include "radio.hpp"
#include <cctype>
#include <cstdio>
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
struct Saved { uint8_t mac[6]; char name[33]; bool on; };
Saved saved[48];
int saved_n = 0;
std::string clean_ssid(const std::string &raw) {
  std::string out;
  for (unsigned char c : raw) {
    if (c == '\r') continue;
    if (c < 32 || c > 126) continue;
    if (out.size() < 32) out.push_back((char)c);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  size_t b = 0;
  while (b < out.size() && out[b] == ' ') b++;
  if (b) out.erase(0, b);
  return out;
}
void save_name(const uint8_t mac[6], const std::string &name) {
  if (name.empty()) return;
  for (int i = 0; i < saved_n; i++) {
    if (!saved[i].on || memcmp(saved[i].mac, mac, 6) != 0) continue;
    snprintf(saved[i].name, sizeof saved[i].name, "%s", name.c_str());
    return;
  }
  if (saved_n >= 48) return;
  auto &s = saved[saved_n++];
  memcpy(s.mac, mac, 6);
  snprintf(s.name, sizeof s.name, "%s", name.c_str());
  s.on = true;
  fprintf(stdout, "NAME %02x%02x%02x%02x%02x%02x %s\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], s.name);
  fflush(stdout);
}
}  // namespace

const char *scan_ssid(const uint8_t mac[6]) {
  for (int i = saved_n - 1; i >= 0; i--)
    if (saved[i].on && memcmp(saved[i].mac, mac, 6) == 0 && saved[i].name[0]) return saved[i].name;
  return "";
}

int parse_iw_scan(const std::string &text, std::vector<Bss> &out) {
  out.clear();
  saved_n = 0;
  Bss cur{};
  std::string cur_name;
  bool have = false, got_sig = false, got_freq = false;
  auto flush = [&]() {
    if (have && got_sig && got_freq) {
      out.push_back(cur);
      if (!cur_name.empty()) save_name(cur.mac, cur_name);
    }
    have = got_sig = got_freq = false;
    cur = Bss{};
    cur_name.clear();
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
    const auto ssid = line.find("SSID:");
    if (ssid != std::string::npos) {
      cur_name = clean_ssid(line.substr(ssid + 5));
      continue;
    }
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
