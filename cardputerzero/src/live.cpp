// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Talks to cyd32-awus-helper. This process has no CAP_NET_ADMIN / CAP_NET_RAW.
#include "live.hpp"
#include "radio.hpp"
#include "Arduino.h"
#include <cstdlib>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
namespace cz {
void ingest_named(const uint8_t mac[6], int8_t rssi, uint16_t mhz, const char *name);
}
namespace {
struct HoldName { uint8_t mac[6]; char name[33]; bool on; };
HoldName held[24];
void hold_name(const uint8_t mac[6], const std::string &n) {
  if (n.empty()) return;
  for (auto &h : held) {
    if (!h.on || memcmp(h.mac, mac, 6) != 0) continue;
    snprintf(h.name, sizeof h.name, "%s", n.c_str());
    return;
  }
  for (auto &h : held) {
    if (h.on) continue;
    memcpy(h.mac, mac, 6);
    snprintf(h.name, sizeof h.name, "%s", n.c_str());
    h.on = true;
    return;
  }
  memcpy(held[0].mac, mac, 6);
  snprintf(held[0].name, sizeof held[0].name, "%s", n.c_str());
  held[0].on = true;
}
const char *held_name(const uint8_t mac[6]) {
  for (const auto &h : held)
    if (h.on && memcmp(h.mac, mac, 6) == 0 && h.name[0]) return h.name;
  return "";
}
int to_child = -1, from_child = -1;
pid_t child = -1;
std::string pending, status = "SIM", helper_path;
bool up = false, stopping = false;
uint32_t restart_at = 0;
int restart_wait = 1000;
size_t hop_i = 0;
uint32_t next_hop = 0, next_scan = 0;
int wifi_pick = 0, bt_pick = 0;  // 0 auto, 1 dongle/usb, 2 built-in
std::string dongle_if, builtin_if, bt_builtin, bt_usb, wifi_now, bt_now;
bool using_dongle = false;
std::string wifi_note = "no wifi", bt_note = "no bt", band_note;
bool six_fail = false;

int nyb(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
bool mac_at(const std::string &s, size_t at, uint8_t mac[6]) {
  if (at + 12 > s.size()) return false;
  for (int i = 0; i < 6; i++) {
    const int hi = nyb(s[at + i * 2]), lo = nyb(s[at + i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    mac[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}
bool unhex(const std::string &s, std::vector<uint8_t> &out) {
  if (s.size() < 2 || (s.size() & 1)) return false;
  out.resize(s.size() / 2);
  for (size_t i = 0; i < out.size(); i++) {
    const int hi = nyb(s[i * 2]), lo = nyb(s[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}
void child_died();
void note_status();
bool note_bt_line(const std::string &line);
// Optional node link: the user's own node addresses, one per line, in
// $CYD32_NODES or ~/.config/cyd32/nodes.txt. Absent file = feature off.
bool load_nodes(cz::NodeList &l) {
  std::string path;
  if (const char *e = getenv("CYD32_NODES")) path = e;
  else if (const char *h = getenv("HOME")) path = std::string(h) + "/.config/cyd32/nodes.txt";
  if (path.empty()) return false;
  FILE *f = fopen(path.c_str(), "r");
  if (!f) return false;
  char buf[1024];
  const size_t n = fread(buf, 1, sizeof buf, f);
  fclose(f);
  return parse_node_list(std::string(buf, n), l) && l.n > 0;
}
void ingest_line(const std::string &line) {
  if (line.compare(0, 5, "NODE ") == 0) {
    int idx = -1, rssi = 0;
    if (sscanf(line.c_str() + 5, "%d %d", &idx, &rssi) == 2 && rssi >= -128 && rssi <= 0) cz::node_rssi_note(idx, (int8_t)rssi, millis());
    return;
  }
  if (line.compare(0, 6, "FRAME ") == 0) {
    std::vector<uint8_t> raw;
    if (!unhex(line.substr(6), raw)) return;
    cz::RxFrame rx;
    if (cz::parse_monitor_frame(raw.data(), raw.size(), rx)) cz::ingest_frame(rx);
  } else if (line.compare(0, 4, "ADV ") == 0) {
    std::vector<uint8_t> raw;
    std::vector<cz::AdvReport> adv;
    if (unhex(line.substr(4), raw) && cz::parse_le_adv_report(raw.data(), raw.size(), adv))
      for (const auto &a : adv) cz::ingest_adv(a);
  }
}
bool read_some() {
  if (from_child < 0) return false;
  char buf[1024];
  const ssize_t n = read(from_child, buf, sizeof buf);
  if (n > 0) { pending.append(buf, buf + n); return true; }
  if (n == 0) { child_died(); return false; }
  return errno == EAGAIN || errno == EWOULDBLOCK;
}
// Pull complete lines. Reply lines (not FRAME/ADV) are returned via `reply` when non-null.
bool take_line(std::string &line) {
  const size_t nl = pending.find('\n');
  if (nl == std::string::npos) return false;
  line = pending.substr(0, nl);
  pending.erase(0, nl + 1);
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return true;
}
bool transact(const std::string &cmd, std::string &reply, int timeout_ms) {
  reply.clear();
  if (to_child < 0) return false;
  const std::string msg = cmd + "\n";
  if (write(to_child, msg.data(), msg.size()) != (ssize_t)msg.size()) return false;
  const uint32_t end = millis() + (uint32_t)timeout_ms;
  while ((int32_t)(millis() - end) < 0) {
    read_some();
    std::string line;
    while (take_line(line)) {
      if (line.compare(0, 6, "FRAME ") == 0 || line.compare(0, 4, "ADV ") == 0) { ingest_line(line); continue; }
      if (note_bt_line(line)) continue;
      reply = line;
      return true;
    }
    usleep(2000);
  }
  return false;
}
std::string field_of(const std::string &line, const char *key) {
  const auto p = line.find(key);
  if (p == std::string::npos) return "";
  const size_t b = p + strlen(key);
  const auto e = line.find(' ', b);
  const std::string v = line.substr(b, e == std::string::npos ? std::string::npos : e - b);
  return v == "-" ? "" : v;
}
std::string wifi_fail(const std::string &reply) {
  const std::string err = reply.compare(0, 4, "ERR ") == 0 ? reply.substr(4) : reply;
  if (err.find("detect result") != std::string::npos || err.find("CYW43439") != std::string::npos ||
      err.find("not mt7921u") != std::string::npos || err.find("name rejected") != std::string::npos || err.empty())
    return "dongle unavailable";
  return "dongle failed";
}
std::string bt_fail(const std::string &reply) {
  std::string err = reply.compare(0, 4, "ERR ") == 0 ? reply.substr(4) : reply;
  if (err == "no hci") return err;
  if (err.find("write") != std::string::npos || err.size() > 16 || err.empty()) return "hci failed";
  return err;
}
bool note_bt_line(const std::string &line) {
  if (line.compare(0, 3, "BT ") != 0) return false;
  std::string n = line.substr(3);
  if (n.find("write") != std::string::npos || n.size() > 16 || n.empty()) n = "hci failed";
  bt_note = n;
  if (n.compare(0, 3, "hci") == 0 && n.find(' ') == std::string::npos) bt_now = n;
  note_status();
  return true;
}
void drop_pipes() {
  if (to_child >= 0) { close(to_child); to_child = -1; }
  if (from_child >= 0) { close(from_child); from_child = -1; }
  pending.clear();
  up = false;
}
void reap_child(bool force) {
  if (child <= 0) return;
  int st = 0;
  const pid_t r = waitpid(child, &st, force ? 0 : WNOHANG);
  if (r == 0 && force) {
    kill(child, SIGTERM);
    waitpid(child, &st, 0);
    child = -1;
    return;
  }
  if (r == child || r < 0) child = -1;
}
void child_died() {
  drop_pipes();
  reap_child(false);
  if (child > 0) reap_child(true);
  using_dongle = false;
  wifi_now.clear();
  bt_now.clear();
  if (!stopping) restart_at = millis() + (uint32_t)restart_wait;
}
void take_name_line(const std::string &line) {
  if (line.size() < 18 || line.compare(0, 5, "NAME ") != 0 || line[17] != ' ') return;
  uint8_t mac[6];
  if (!mac_at(line, 5, mac)) return;
  std::string name = line.substr(18);
  if (name.size() > 32) name.resize(32);
  hold_name(mac, name);
}
void note_status() {
  status = wifi_note + " " + bt_note;
  if (!band_note.empty()) { status.push_back(' '); status += band_note; }
}
bool want_dongle() {
  if (wifi_pick == 1) return true;
  if (wifi_pick == 2) return false;
  return !dongle_if.empty();
}
std::string want_bt() {
  if (bt_pick == 1) return bt_usb;
  if (bt_pick == 2) return bt_builtin;
  return !bt_builtin.empty() ? bt_builtin : bt_usb;
}
void apply_radio() {
  std::string reply;
  const bool dongle = want_dongle() && !dongle_if.empty();
  const std::string bt = want_bt();
  if (using_dongle && (!dongle || wifi_now != dongle_if)) {
    transact("RESTORE", reply, 4000);
    using_dongle = false;
    wifi_now.clear();
  }
  if (wifi_pick == 1 && dongle_if.empty()) {
    wifi_now.clear();
    wifi_note = "dongle absent";
  } else if (dongle && !using_dongle) {
    if (transact("ARM " + dongle_if, reply, 4000) && reply.compare(0, 2, "OK") == 0) {
      std::string opened;
      if (transact("OPEN", opened, 1500) && opened.compare(0, 2, "OK") == 0) {
        using_dongle = true;
        wifi_now = dongle_if;
        wifi_note = "dongle " + dongle_if;
        next_hop = millis() + 125;
        hop_i = 0;
      } else {
        transact("RESTORE", reply, 4000);
        using_dongle = false;
        wifi_now.clear();
        wifi_note = opened.compare(0, 4, "ERR ") == 0 ? wifi_fail(opened) : "dongle failed";
      }
    } else {
      using_dongle = false;
      wifi_now.clear();
      wifi_note = reply.compare(0, 4, "ERR ") == 0 ? wifi_fail(reply) : "dongle failed";
    }
  } else if (using_dongle) {
    wifi_note = "dongle " + wifi_now;
  } else if (!dongle) {
    wifi_now.clear();
    if (wifi_pick != 1 && !builtin_if.empty()) {
      wifi_now = builtin_if;
      wifi_note = wifi_now;
      next_scan = millis();
    } else {
      wifi_note = wifi_pick == 1 ? "dongle absent" : "no wifi";
    }
  }
  if (bt.empty()) {
    transact("BLEOFF", reply, 800);
    bt_now.clear();
    bt_note = "no bt";
  } else if (bt_now == bt) {
    bt_note = bt;
  } else {
    std::string off;
    transact("BLEOFF", off, 800);
    if (!transact("BLE " + bt, reply, 5000) || reply.compare(0, 2, "OK") != 0) {
      // The helper retries a dead socket. BLEOFF here would drop that retry
      // and is the path that used to power down an adapter we do not own.
      bt_now.clear();
      bt_note = bt_fail(reply);
    } else {
      bt_now = bt;
      bt_note = bt;
    }
  }
  note_status();
}
bool collect_scan(int timeout_ms) {
  const uint32_t end = millis() + (uint32_t)timeout_ms;
  while ((int32_t)(millis() - end) < 0) {
    read_some();
    std::string line;
    bool any = false;
    while (take_line(line)) {
      any = true;
      if (line.compare(0, 5, "NAME ") == 0) {
        take_name_line(line);
      } else if (line.compare(0, 4, "BSS ") == 0) {
        const std::string rest = line.substr(4);
        const auto s1 = rest.find(' ');
        const auto s2 = s1 == std::string::npos ? std::string::npos : rest.find(' ', s1 + 1);
        if (s1 == std::string::npos || s2 == std::string::npos || rest.size() < 12) continue;
        uint8_t mac[6];
        bool ok = true;
        for (int i = 0; i < 6; i++) {
          const int hi = nyb(rest[i * 2]), lo = nyb(rest[i * 2 + 1]);
          if (hi < 0 || lo < 0) { ok = false; break; }
          mac[i] = (uint8_t)((hi << 4) | lo);
        }
        if (!ok) continue;
        cz::ingest_named(mac, (int8_t)atoi(rest.c_str() + s1 + 1), (uint16_t)atoi(rest.c_str() + s2 + 1), held_name(mac));
      } else if (note_bt_line(line)) {
        continue;
      } else if (line.compare(0, 4, "END ") == 0 || line.compare(0, 4, "ERR ") == 0) {
        return line.compare(0, 4, "END ") == 0;
      } else if (line.compare(0, 6, "FRAME ") == 0 || line.compare(0, 4, "ADV ") == 0) {
        ingest_line(line);
      }
    }
    if (!any) usleep(2000);
  }
  return false;
}
const char *header_radio() {
  static char b[64];
  cz::format_radio(b, sizeof b, !using_dongle, six_fail);
  return b;
}
}  // namespace

bool try_restart() {
  if (stopping || helper_path.empty() || up) return false;
  if ((int32_t)(millis() - restart_at) < 0) return false;
  std::string err;
  if (!live_start(helper_path, "/sys", err)) {
    restart_wait = restart_wait < 4000 ? restart_wait * 2 : 4000;
    restart_at = millis() + (uint32_t)restart_wait;
    status = err.empty() || err.size() > 24 ? "helper down" : err;
    return false;
  }
  restart_wait = 1000;
  return true;
}
bool live_start(const std::string &helper, const std::string &sysfs, std::string &err) {
  (void)sysfs;  // helper privileged modes are hard-coded to /sys
  helper_path = helper;
  if (up || child > 0 || to_child >= 0) {
    drop_pipes();
    reap_child(true);
  }

  int in[2], out[2];
  if (pipe(in) != 0 || pipe(out) != 0) { err = "pipe"; status = err; return false; }
  child = fork();
  if (child < 0) { err = "fork"; status = err; return false; }
  if (child == 0) {
    dup2(in[0], 0);
    dup2(out[1], 1);
    close(in[0]); close(in[1]); close(out[0]); close(out[1]);
    execl(helper.c_str(), helper.c_str(), "serve", (char *)nullptr);
    _exit(127);
  }
  close(in[0]);
  close(out[1]);
  to_child = in[1];
  from_child = out[0];
  fcntl(from_child, F_SETFL, O_NONBLOCK);
  std::string reply;
  if (!transact("DETECT", reply, 1500)) {
    err = "helper did not answer DETECT";
    status = err;
    drop_pipes();
    reap_child(true);
    return false;
  }
  if (!transact("PORTS", reply, 1500) || reply.compare(0, 6, "PORTS ") != 0) {
    err = "helper did not answer PORTS";
    status = err;
    if (to_child >= 0) (void)write(to_child, "QUIT\n", 5);
    drop_pipes();
    reap_child(true);
    return false;
  }
  dongle_if = field_of(reply, "dongle=");
  builtin_if = field_of(reply, "builtin=");
  bt_builtin = field_of(reply, "bt=");
  bt_usb = field_of(reply, "usb=");
  up = true;
  apply_radio();
  if (!up) { err = "helper down"; return false; }
  cz::node_rssi_reset();
  cz::NodeList nodes;
  if (load_nodes(nodes)) transact(cz::node_list_cmd(nodes), reply, 800);
  err.clear();
  return true;
}

void live_poll() {
  if (stopping) return;
  if (!up) { try_restart(); return; }
  if (child > 0) {
    int st = 0;
    if (waitpid(child, &st, WNOHANG) == child) { child = -1; child_died(); return; }
  }
  if (!read_some() && !up) return;
  std::string line;
  while (take_line(line)) {
    if (note_bt_line(line)) continue;
    if (line.compare(0, 5, "NAME ") == 0) { take_name_line(line); continue; }
    if (line.compare(0, 4, "BSS ") == 0) continue;
    ingest_line(line);
  }
  if (using_dongle) {
    if ((int32_t)(millis() - next_hop) < 0) return;
    next_hop = millis() + 125;
    const auto &table = cz::hop_table();
    if (table.empty()) return;
    bool tried6 = false;
    for (size_t n = 0; n < table.size(); n++) {
      const auto &ch = table[hop_i % table.size()];
      if (tried6 && ch.band == 60) { hop_i++; continue; }
      hop_i++;
      std::string reply;
      if (!transact("HOP " + std::to_string(ch.mhz), reply, 400)) break;
      if (reply.compare(0, 2, "OK") == 0) {
        if (ch.band == 60) {
          six_fail = false;
          band_note.clear();
        }
        note_status();
        break;
      }
      if (ch.band == 60) {
        six_fail = true;
        band_note = "6 no";
        note_status();
        tried6 = true;
        continue;
      }
      note_status();
      break;
    }
    return;
  }
  if (wifi_now.empty() || wifi_now == dongle_if) return;
  if ((int32_t)(millis() - next_scan) < 0) return;
  next_scan = millis() + 12000;
  if (to_child < 0) return;
  const std::string msg = "WSCAN " + wifi_now + "\n";
  if (write(to_child, msg.data(), msg.size()) != (ssize_t)msg.size()) return;
  collect_scan(7000);
}

void live_stop() {
  stopping = true;
  if (to_child >= 0) {
    const char *msg = "RESTORE\nQUIT\n";
    (void)write(to_child, msg, strlen(msg));
    close(to_child);
    to_child = -1;
  }
  if (from_child >= 0) { close(from_child); from_child = -1; }
  if (child > 0) {
    int st = 0;
    for (int i = 0; i < 20 && waitpid(child, &st, WNOHANG) == 0; i++) usleep(10000);
    if (waitpid(child, &st, WNOHANG) == 0) { kill(child, SIGTERM); waitpid(child, &st, 0); }
    child = -1;
  }
  up = false;
}

void live_set_status(const std::string &s) { if (!s.empty()) status = s; }
const char *live_status() {
  static std::string s;
  char nodes[64];
  s = status;
  if (cz::node_rssi_line(nodes, sizeof nodes, millis())) s += std::string(" ") + nodes;
  return s.c_str();
}
const char *live_header_radio() { return header_radio(); }
bool live_radio_up() { return up; }
const char *live_wifi_src() {
  if (wifi_pick == 1) return "dongle";
  if (wifi_pick == 2) return "builtin";
  return "auto";
}
const char *live_bt_src() {
  if (bt_pick == 1) return "usb";
  if (bt_pick == 2) return "builtin";
  return "auto";
}
bool live_set_wifi_src(int which) {
  if (!up || which < 0 || which > 2) return false;
  wifi_pick = which;
  apply_radio();
  return true;
}
bool live_set_bt_src(int which) {
  if (!up || which < 0 || which > 2) return false;
  bt_pick = which;
  apply_radio();
  return true;
}
