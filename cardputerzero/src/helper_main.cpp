// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Privileged helper (CAP_NET_ADMIN, CAP_NET_RAW). The UI does not run as root.
// Commands: detect, dry-arm, dry-restore, arm, restore, hop, serve.
// serve also takes NODES <mac,...> (optional node link, own devices only).
// Privileged modes always read real /sys. --sys is refused here; only
// cyd32-radio-test and the unprivileged UI --dry-run may point at a fake tree.
#include "radio.hpp"
#include "exec_posix.hpp"
#include "capture.hpp"
#include "ble_sock.hpp"
#include <cstdlib>
#include <errno.h>
#include <iostream>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <memory>
#include <vector>
namespace {
constexpr const char *kSys = "/sys";
volatile sig_atomic_t g_stop = 0;
void on_sig(int) { g_stop = 1; }

void usage() {
  std::cerr <<
      "cyd32-awus-helper detect\n"
      "cyd32-awus-helper dry-arm --if NAME --type TYPE --nm yes|no\n"
      "cyd32-awus-helper dry-restore --if NAME --type TYPE --nm yes|no\n"
      "cyd32-awus-helper arm --if NAME\n"
      "cyd32-awus-helper restore --if NAME --type TYPE --nm yes|no\n"
      "cyd32-awus-helper hop --if NAME --mhz N\n"
      "cyd32-awus-helper serve\n";
}

bool has_flag(int argc, char **argv, const char *key) {
  for (int i = 1; i < argc; i++)
    if (std::string(argv[i]) == key) return true;
  return false;
}

int refuse_sys_flag() {
  std::cerr << "cyd32-awus-helper: --sys is not accepted in privileged mode\n";
  return 2;
}

// N2: 2.4 GHz, 5 GHz, and the 6 GHz subset used by the hop table.
bool freq_ok(int mhz) {
  if (mhz >= 2412 && mhz <= 2484) return true;
  if (mhz >= 5000 && mhz <= 5924) return true;
  if (mhz >= 5955 && mhz <= 7115) return true;
  return false;
}

std::string arg(int argc, char **argv, const std::string &key, const std::string &def = "") {
  for (int i = 1; i + 1 < argc; i++)
    if (key == argv[i]) return argv[i + 1];
  return def;
}

cz::SavedLink link_from_args(int argc, char **argv) {
  cz::SavedLink s;
  s.ifname = arg(argc, argv, "--if");
  s.type = arg(argc, argv, "--type", "managed");
  s.nm_managed = arg(argc, argv, "--nm", "yes") != "no";
  return s;
}

void print_plan(const char *title, const std::vector<cz::Cmd> &cmds) {
  std::cout << "# " << title << "\n";
  for (const auto &c : cmds) std::cout << cz::join_cmd(c) << "\n";
}

std::string hex_of(const uint8_t *p, size_t n) {
  static const char *k = "0123456789abcdef";
  std::string s;
  s.resize(n * 2);
  for (size_t i = 0; i < n; i++) {
    s[i * 2] = k[p[i] >> 4];
    s[i * 2 + 1] = k[p[i] & 0xf];
  }
  return s;
}

int cmd_detect() {
  const auto d = cz::detect_ifaces(kSys);
  for (const auto &iface : d.ifaces) {
    std::cout << (iface.internal ? "skip " : "see ") << iface.name
              << " driver=" << (iface.driver.empty() ? "-" : iface.driver)
              << " usb=" << (iface.usb_id.empty() ? "-" : iface.usb_id);
    if (iface.internal) std::cout << " reason=internal";
    else if (iface.driver == "mt7921u")
      std::cout << " module=" << (iface.out_of_tree ? "out-of-tree" : iface.in_kernel ? "in-kernel" : "unloaded");
    std::cout << "\n";
  }
  std::cout << "chosen " << (d.chosen.empty() ? "none" : d.chosen) << "\n";
  if (!d.note.empty()) std::cout << "note " << d.note << "\n";
  return d.chosen.empty() ? 1 : 0;
}

int allow_iface(const std::string &ifname, std::string &why) {
  const auto d = cz::detect_ifaces(kSys);
  if (!cz::arm_allowed(d, ifname, why)) return 1;
  return 0;
}

int serve() {
  std::unique_ptr<cz::Exec> ex(cz::new_posix_exec());
  cz::Session session(*ex);
  signal(SIGINT, on_sig);
  signal(SIGTERM, on_sig);
  signal(SIGHUP, on_sig);
  std::string line, armed_if, ble_want, ble_shown;
  int pfd = -1, bfd = -1, ble_cool = 0, wifi_cool = 0;
  auto ble_close = [&]() {
    if (bfd >= 0) { cz::close_passive_hci(bfd); bfd = -1; }
  };
  auto say_bt = [&](const std::string &note) {
    std::string n = note;
    if (n.find("write") != std::string::npos || n.size() > 16) n = "hci failed";
    if (n == ble_shown) return;
    ble_shown = n;
    std::cout << "BT " << n << "\n" << std::flush;
  };
  auto ble_open = [&](bool announce) -> std::string {
    std::string err;
    if (ble_want.empty()) { err = "no hci"; return err; }
    ble_close();
    bfd = cz::open_passive_hci(ble_want, err);
    if (bfd < 0) {
      ble_cool = 8;
      if (err.empty() || err.find("write") != std::string::npos) err = "hci failed";
      if (announce) say_bt(err);
    } else {
      ble_cool = 0;
      err.clear();
      if (announce) say_bt(ble_want);
    }
    return err;
  };
  auto restore_now = [&]() {
    if (pfd >= 0) { close(pfd); pfd = -1; }
    if (bfd >= 0) { cz::close_passive_hci(bfd); bfd = -1; }
    if (session.armed()) {
      std::string err;
      if (!session.restore(err)) std::cerr << "restore: " << err << "\n";
    }
    armed_if.clear();
  };
  cz::NodeList nodes;  // optional node link whitelist (NODES command), RAM only
  while (!g_stop) {
    pollfd fds[3];
    int nfd = 0;
    fds[nfd++] = pollfd{0, POLLIN, 0};
    if (pfd >= 0) fds[nfd++] = pollfd{pfd, POLLIN, 0};
    if (bfd >= 0) fds[nfd++] = pollfd{bfd, POLLIN, 0};
    const int pr = poll(fds, nfd, 200);
    if (pr < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (fds[0].revents & POLLIN) {
      char buf[512];
      const ssize_t n = read(0, buf, sizeof buf);
      if (n <= 0) break;
      line.append(buf, buf + n);
      size_t nl;
      while ((nl = line.find('\n')) != std::string::npos) {
        std::string cmd = line.substr(0, nl);
        line.erase(0, nl + 1);
        if (!cmd.empty() && cmd.back() == '\r') cmd.pop_back();
        if (cmd == "QUIT" || cmd.empty()) { restore_now(); std::cout << "BYE\n" << std::flush; return 0; }
        if (cmd == "DETECT") {
          const auto d = cz::detect_ifaces(kSys);
          if (d.chosen.empty()) std::cout << "NONE " << d.note << "\n";
          else std::cout << "CHOSEN " << d.chosen << " " << d.note << "\n";
          std::cout << std::flush;
        } else if (cmd.compare(0, 4, "ARM ") == 0) {
          cz::SavedLink s;
          s.ifname = cmd.substr(4);
          s.type = "managed";
          s.nm_managed = true;
          const auto d = cz::detect_ifaces(kSys);
          std::string err;
          if (!session.arm(d, s, err)) {
            armed_if.clear();
            std::cout << "ERR " << err << "\n";
          } else {
            armed_if = s.ifname;
            std::cout << "OK\n";
          }
          std::cout << std::flush;
        } else if (cmd == "OPEN") {
          if (!session.armed() || armed_if.empty()) {
            std::cout << "ERR not armed\n" << std::flush;
            continue;
          }
          std::string err;
          if (pfd >= 0) { std::cout << "OK\n" << std::flush; continue; }
          pfd = cz::open_rx_socket(armed_if, err);
          std::cout << (pfd < 0 ? "ERR " + err : "OK") << "\n" << std::flush;
        } else if (cmd.compare(0, 4, "HOP ") == 0) {
          std::string err;
          const int mhz = std::atoi(cmd.c_str() + 4);
          if (!freq_ok(mhz)) std::cout << "ERR bad freq\n";
          else if (!session.hop(mhz, err)) std::cout << "ERR " << err << "\n";
          else std::cout << "OK " << mhz << "\n";
          std::cout << std::flush;
        } else if (cmd == "PORTS") {
          const auto d = cz::detect_ifaces(kSys);
          const std::string builtin = cz::find_builtin_wifi(d);
          const std::string bt = cz::find_internal_hci(kSys);
          const std::string usb = cz::find_usb_hci(kSys);
          auto dash = [](const std::string &s) { return s.empty() ? std::string("-") : s; };
          std::cout << "PORTS dongle=" << dash(d.chosen) << " builtin=" << dash(builtin)
                    << " bt=" << dash(bt) << " usb=" << dash(usb) << "\n" << std::flush;
        } else if (cmd.compare(0, 6, "WSCAN ") == 0) {
          std::string ifn = cmd.substr(6);
          while (!ifn.empty() && ifn.back() == ' ') ifn.pop_back();
          const auto d = cz::detect_ifaces(kSys);
          std::string why;
          if (!cz::builtin_scan_allowed(d, ifn, why)) {
            std::cout << "ERR " << why << "\n" << std::flush;
            continue;
          }
          const cz::Cmd scan = cz::plan_builtin_scan(ifn);
          for (const auto &a : scan.argv)
            if (a == "monitor" || a == "type") {
              std::cout << "ERR scan plan touched the interface type\n" << std::flush;
              why = "bad";
              break;
            }
          if (!why.empty()) continue;
          std::string out, err;
          if (ex->run(scan.argv, out, err) != 0) {
            std::cout << "ERR iw scan\n" << std::flush;
            continue;
          }
          std::vector<cz::Bss> rows;
          cz::parse_iw_scan(out, rows);
          for (const auto &b : rows) {
            std::cout << "BSS " << hex_of(b.mac, 6) << " " << (int)b.rssi << " " << b.mhz << "\n";
          }
          std::cout << "END " << rows.size() << "\n" << std::flush;
        } else if (cmd == "BLE" || cmd.compare(0, 4, "BLE ") == 0 || cmd == "BLEOFF") {
          if (cmd == "BLEOFF") {
            ble_want.clear();
            ble_close();
            ble_shown.clear();
            ble_cool = 0;
            std::cout << "OK\n" << std::flush;
            continue;
          }
          std::string want;
          if (cmd == "BLE") want = cz::find_internal_hci(kSys);
          else want = cmd.substr(4);
          while (!want.empty() && want.front() == ' ') want.erase(want.begin());
          const std::string internal = cz::find_internal_hci(kSys);
          const std::string usb = cz::find_usb_hci(kSys);
          if (!cz::hci_name_ok(want) || (want != internal && want != usb)) {
            ble_want.clear();
            ble_close();
            std::cout << "ERR no hci\n" << std::flush;
            continue;
          }
          ble_want = want;
          const std::string err = ble_open(false);
          std::cout << (bfd < 0 ? "ERR " + err : "OK " + want) << "\n" << std::flush;
        } else if (cmd == "STOP") {
          if (pfd >= 0) { close(pfd); pfd = -1; }
          ble_want.clear();
          ble_close();
          std::cout << "OK\n" << std::flush;
        } else if (cmd == "RESTORE") {
          restore_now();
          std::cout << "OK\n" << std::flush;
        } else if (cmd.compare(0, 6, "NODES ") == 0 || cmd == "NODES") {
          cz::NodeList l;
          const bool ok = cz::parse_node_list(cmd.size() > 6 ? cmd.substr(6) : std::string(), l);
          if (ok) nodes = l;
          std::cout << (ok ? "OK " + std::to_string(l.n) : std::string("ERR nodes")) << "\n" << std::flush;
        } else {
          std::cout << "ERR unknown\n" << std::flush;
        }
      }
    }
    if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) break;
    auto read_sock = [&](int &fd, int slot, bool wifi) {
      if (fd < 0 || slot >= nfd) return;
      const short rev = fds[slot].revents;
      if (rev & (POLLERR | POLLHUP | POLLNVAL)) {
        if (wifi) { close(fd); fd = -1; wifi_cool = 8; }
        else { ble_close(); ble_cool = 8; }
        return;
      }
      if (!(rev & POLLIN)) return;
      uint8_t buf[2048];
      const ssize_t n = recv(fd, buf, sizeof buf, 0);
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
      if (n <= 0) {
        if (wifi) { if (fd >= 0) close(fd); fd = -1; wifi_cool = 8; }
        else { ble_close(); ble_cool = 8; }
        return;
      }
      if (wifi) {
        // Our own nodes: index and RSSI only, never the frame.
        int8_t nr = 0;
        uint16_t nmhz = 0;
        const int ni = cz::match_node_frame(buf, (size_t)n, nodes, nr, nmhz);
        if (ni >= 0) {
          std::cout << "NODE " << ni << " " << (int)nr << "\n" << std::flush;
          return;
        }
        cz::RxFrame rx;
        if (cz::parse_monitor_frame(buf, (size_t)n, rx) && rx.accepted)
          std::cout << "FRAME " << hex_of(buf, (size_t)n) << "\n" << std::flush;
      } else {
        std::vector<cz::AdvReport> adv;
        if (cz::parse_le_adv_report(buf, (size_t)n, adv) && !adv.empty())
          std::cout << "ADV " << hex_of(buf, (size_t)n) << "\n" << std::flush;
      }
    };
    int slot = 1;
    if (pfd >= 0) read_sock(pfd, slot++, true);
    if (bfd >= 0) read_sock(bfd, slot, false);
    if (bfd < 0 && !ble_want.empty() && !g_stop) {
      if (ble_cool > 0) ble_cool--;
      else ble_open(true);
    }
    if (pfd < 0 && session.armed() && !armed_if.empty() && !g_stop) {
      if (wifi_cool > 0) wifi_cool--;
      else {
        std::string err;
        pfd = cz::open_rx_socket(armed_if, err);
        if (pfd < 0) wifi_cool = 8;
      }
    }
  }
  restore_now();
  return 0;
}
}  // namespace

int main(int argc, char **argv) {
  if (argc < 2) { usage(); return 2; }
  const std::string cmd = argv[1];
  if (cmd == "detect" || cmd == "arm" || cmd == "restore" || cmd == "hop" || cmd == "serve") {
    if (has_flag(argc, argv, "--sys")) return refuse_sys_flag();
  }
  if (cmd == "detect") return cmd_detect();
  if (cmd == "dry-arm" || cmd == "dry-restore") {
    const auto s = link_from_args(argc, argv);
    if (!cz::ifname_ok(s.ifname)) { std::cerr << "bad --if\n"; return 2; }
    if (cmd == "dry-arm") print_plan("arm", cz::plan_arm(s));
    print_plan("restore", cz::plan_restore(s));
    return 0;
  }
  std::unique_ptr<cz::Exec> ex(cz::new_posix_exec());
  cz::Session session(*ex);
  if (cmd == "arm") {
    cz::SavedLink link = link_from_args(argc, argv);
    if (link.type.empty()) link.type = "managed";
    const auto d = cz::detect_ifaces(kSys);
    std::string err;
    if (!session.arm(d, link, err)) { std::cerr << err << "\n"; return 1; }
    std::cout << "armed " << link.ifname << "\n";
    return 0;
  }
  if (cmd == "restore") {
    const auto s = link_from_args(argc, argv);
    if (s.type != "managed") {
      std::cerr << "cyd32-awus-helper: --type accepts only managed\n";
      return 2;
    }
    std::string why;
    if (allow_iface(s.ifname, why) != 0) { std::cerr << why << "\n"; return 1; }
    std::unique_ptr<cz::Exec> live(cz::new_posix_exec());
    for (const auto &c : cz::plan_restore(s)) {
      std::string out, e;
      if (live->run(c.argv, out, e) != 0) { std::cerr << cz::join_cmd(c) << " " << e << "\n"; return 1; }
    }
    std::cout << "restored " << s.ifname << "\n";
    return 0;
  }
  if (cmd == "hop") {
    const auto s = link_from_args(argc, argv);
    const int mhz = std::atoi(arg(argc, argv, "--mhz", "0").c_str());
    if (!freq_ok(mhz)) {
      std::cerr << "cyd32-awus-helper: --mhz is not an allowed frequency\n";
      return 2;
    }
    std::string why;
    if (allow_iface(s.ifname, why) != 0) { std::cerr << why << "\n"; return 1; }
    std::string out, e;
    const auto c = cz::plan_hop(s.ifname, mhz);
    if (ex->run(c.argv, out, e) != 0) { std::cerr << e << "\n"; return 1; }
    std::cout << "hop " << mhz << "\n";
    return 0;
  }
  if (cmd == "serve") return serve();
  usage();
  return 2;
}
