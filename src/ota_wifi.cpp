// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "ota_wifi.h"
#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

namespace {
constexpr const char *kNs = "cyd32ota";
bool haveSsid = false, havePass = false;
char line[16 + ota_wifi::kPassMax + 2];
size_t lineLen = 0;
bool overflow = false;

void refresh() {
  Preferences p;
  haveSsid = havePass = false;
  if (!p.begin(kNs, false)) return;  // read-write: creates the namespace, no NOT_FOUND log on a fresh device
  haveSsid = p.isKey("ssid") && p.getString("ssid", "").length() > 0;
  havePass = p.isKey("pass") && p.getString("pass", "").length() >= 8;
  p.end();
}
bool put(const char *key, const char *v) {
  Preferences p;
  if (!p.begin(kNs, false)) return false;
  const bool ok = p.putString(key, v) == strlen(v);
  p.end();
  return ok;
}
void handle(char *l) {
  if (strncmp(l, "ota-wifi", 8) != 0 || (l[8] != ' ' && l[8] != 0)) return;
  const char *a = l[8] ? l + 9 : l + 8;
  if (strncmp(a, "ssid ", 5) == 0) {
    const size_t n = strlen(a + 5);
    if (n == 0 || n > ota_wifi::kSsidMax) { Serial.println("ota-wifi: SSID must be 1-32 bytes"); return; }
    Serial.println(put("ssid", a + 5) ? "ota-wifi: SSID saved" : "ota-wifi: NVS write failed");
  } else if (strncmp(a, "pass ", 5) == 0) {
    const size_t n = strlen(a + 5);
    if (n < 8 || n > ota_wifi::kPassMax) { Serial.println("ota-wifi: passphrase must be 8-63 characters"); return; }
    Serial.println(put("pass", a + 5) ? "ota-wifi: passphrase saved" : "ota-wifi: NVS write failed");
  } else if (strcmp(a, "clear") == 0) {
    Preferences p;
    if (p.begin(kNs, false)) { p.clear(); p.end(); }
    Serial.println("ota-wifi: cleared");
  } else if (strcmp(a, "show") == 0) {
    char ssid[ota_wifi::kSsidMax + 1], pass[ota_wifi::kPassMax + 1];
    if (ota_wifi::load(ssid, pass)) Serial.printf("ota-wifi: SSID \"%s\", passphrase set\n", ssid);
    else Serial.println("ota-wifi: not configured");
    memset(pass, 0, sizeof pass);
  } else {
    Serial.println("ota-wifi: commands are ssid <name>, pass <passphrase>, show, clear");
  }
  refresh();
}
}  // namespace

namespace ota_wifi {
void begin() { refresh(); }
bool configured() { return haveSsid && havePass; }
bool load(char (&ssid)[kSsidMax + 1], char (&pass)[kPassMax + 1]) {
  ssid[0] = pass[0] = 0;
  Preferences p;
  if (!p.begin(kNs, false)) return false;
  if (p.isKey("ssid")) p.getString("ssid", ssid, sizeof ssid);
  if (p.isKey("pass")) p.getString("pass", pass, sizeof pass);
  p.end();
  return ssid[0] && strlen(pass) >= 8;
}
void pollSerial() {
  while (Serial.available() > 0) {
    const int c = Serial.read();
    if (c < 0) return;
    if (c == '\r') continue;
    if (c == '\n') {
      line[lineLen] = 0;
      if (!overflow) handle(line);
      memset(line, 0, sizeof line);  // the passphrase does not stay in RAM
      lineLen = 0;
      overflow = false;
      continue;
    }
    if (lineLen + 1 < sizeof line) line[lineLen++] = (char)c;
    else overflow = true;
  }
}
}  // namespace ota_wifi
