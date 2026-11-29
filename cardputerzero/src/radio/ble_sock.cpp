// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Opens a Bluetooth HCI socket and programs a passive LE scan (scan type 0).
#include "ble_sock.hpp"
#include "radio.hpp"
#include <errno.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#ifndef HCIDEVUP
#define HCIDEVUP _IOW('H', 201, int)
#endif
#ifndef HCIDEVDOWN
#define HCIDEVDOWN _IOW('H', 202, int)
#endif
#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#ifndef BTPROTO_HCI
#define BTPROTO_HCI 1
#endif
#ifndef SOL_HCI
#define SOL_HCI 0
#endif
#ifndef HCI_FILTER
#define HCI_FILTER 2
#endif
namespace {
struct sockaddr_hci {
  sa_family_t hci_family;
  unsigned short hci_dev;
  unsigned short hci_channel;
};
int hci_index(const std::string &name) {
  if (name.size() < 4 || name.compare(0, 3, "hci") != 0) return -1;
  int n = 0;
  for (size_t i = 3; i < name.size(); i++) {
    if (name[i] < '0' || name[i] > '9') return -1;
    n = n * 10 + (name[i] - '0');
  }
  return n;
}
struct HciFilter {
  uint32_t type_mask;
  uint32_t event_mask[2];
  uint16_t opcode;
};
bool event_status(const uint8_t *evt, size_t n, uint16_t opcode, uint8_t &status) {
  if (!evt || n < 7 || evt[0] != 0x04) return false;
  if (evt[1] == 0x0E) {
    if (evt[2] < 4 || (size_t)evt[2] + 3 > n) return false;
    const uint16_t op = (uint16_t)(evt[4] | (evt[5] << 8));
    if (op != opcode) return false;
    status = evt[6];
    return true;
  }
  if (evt[1] == 0x0F) {
    if (evt[2] < 4 || n < 7) return false;
    const uint16_t op = (uint16_t)(evt[5] | (evt[6] << 8));
    if (op != opcode) return false;
    status = evt[3];
    return true;
  }
  return false;
}
bool wait_status(int fd, uint16_t opcode, std::string &err) {
  for (int i = 0; i < 8; i++) {
    pollfd p{};
    p.fd = fd;
    p.events = POLLIN;
    const int pr = poll(&p, 1, 50);
    if (pr < 0) {
      if (errno == EINTR) continue;
      err = "hci read";
      return false;
    }
    if (pr == 0) continue;
    uint8_t buf[260];
    const ssize_t n = read(fd, buf, sizeof buf);
    if (n <= 0) { err = "hci read"; return false; }
    uint8_t st = 0xff;
    if (!event_status(buf, (size_t)n, opcode, st)) continue;
    if (st == 0) return true;
    err = "hci status " + std::to_string((unsigned)st);
    return false;
  }
  err = "hci no status";
  return false;
}
const char *write_why() {
  if (errno == ENODEV || errno == ENETDOWN || errno == EHOSTDOWN) return "down";
  if (errno == EBUSY || errno == EAGAIN || errno == EWOULDBLOCK) return "busy";
  if (errno == EPERM || errno == EACCES) return "perm";
  return "failed";
}
bool write_cmd(int fd, const cz::HciCmd &cmd, std::string &err) {
  const ssize_t n = write(fd, cmd.bytes, cmd.len);
  if (n != (ssize_t)cmd.len) {
    err = n < 0 ? write_why() : "failed";
    return false;
  }
  if (cmd.len < 3) { err = "failed"; return false; }
  const uint16_t opcode = (uint16_t)(cmd.bytes[1] | (cmd.bytes[2] << 8));
  return wait_status(fd, opcode, err);
}
int raised_idx = -1;
int raised_fd = -1;
bool bring_up(int fd, int idx) {
  if (ioctl(fd, HCIDEVUP, idx) == 0) {
    raised_idx = idx;
    raised_fd = fd;
    return true;
  }
  return errno == EALREADY;
}
void down_if_raised(int fd) {
  if (fd < 0 || raised_idx < 0 || fd != raised_fd) return;
  const int idx = raised_idx;
  raised_idx = -1;
  raised_fd = -1;
  (void)ioctl(fd, HCIDEVDOWN, idx);
}
bool scan_cmds(int fd, std::string &err) {
  const cz::HciCmd params = cz::le_set_scan_params_passive();
  const cz::HciCmd enable = cz::le_set_scan_enable(true);
  return write_cmd(fd, params, err) && write_cmd(fd, enable, err);
}
bool set_filter(int fd, bool le_meta, std::string &err) {
  HciFilter flt{};
  flt.type_mask = 1u << 0x04;
  flt.event_mask[0] = (1u << 0x0E) | (1u << 0x0F);
  if (le_meta) flt.event_mask[1] |= 1u << (0x3E & 31);
  if (setsockopt(fd, SOL_HCI, HCI_FILTER, &flt, sizeof flt) != 0) {
    err = "hci filter";
    return false;
  }
  return true;
}
}  // namespace
namespace cz {
int open_passive_hci(const std::string &hci_name, std::string &err) {
  const int idx = hci_index(hci_name);
  if (idx < 0) { err = "bad hci name"; return -1; }
  const int fd = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
  if (fd < 0) { err = hci_name + " socket"; return -1; }
  sockaddr_hci addr;
  memset(&addr, 0, sizeof addr);
  addr.hci_family = AF_BLUETOOTH;
  addr.hci_dev = (unsigned short)idx;
  addr.hci_channel = 0;
  if (bind(fd, (sockaddr *)&addr, sizeof addr) != 0) {
    err = hci_name + " bind";
    close(fd);
    return -1;
  }
  if (!set_filter(fd, false, err)) {
    err = hci_name + " filter";
    down_if_raised(fd);
    close(fd);
    return -1;
  }
  const bool up = bring_up(fd, idx);
  if (!scan_cmds(fd, err) && !(bring_up(fd, idx) && scan_cmds(fd, err))) {
    std::string why = err;
    if (why.compare(0, 4, "hci ") == 0) why.erase(0, 4);
    if (why.empty() || why == "read" || why == "no status") why = up ? "failed" : "down";
    err = hci_name + " " + why;
    down_if_raised(fd);
    close(fd);
    return -1;
  }
  // Command events stay. LE Meta (0x3E) is added once the scan is enabled.
  if (!set_filter(fd, true, err)) {
    err = hci_name + " filter";
    down_if_raised(fd);
    close(fd);
    return -1;
  }
  err.clear();
  return fd;
}

void close_passive_hci(int fd) {
  if (fd < 0) return;
  const HciCmd off = le_set_scan_enable(false);
  (void)write(fd, off.bytes, off.len);
  // Only an adapter this session raised with HCIDEVUP. An already-up hci0 stays up.
  down_if_raised(fd);
  close(fd);
}
}  // namespace cz
