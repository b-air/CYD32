// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Opens a Bluetooth HCI socket and programs a passive LE scan (scan type 0).
// HCIDEVDOWN is issued only for an adapter this session moved from down to up.
#include "ble_sock.hpp"
#include "radio.hpp"
#include <stddef.h>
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
#ifndef HCIGETDEVINFO
#define HCIGETDEVINFO _IOR('H', 211, int)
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
struct bdaddr_t { uint8_t b[6]; };
struct hci_dev_stats {
  uint32_t err_rx, err_tx, cmd_tx, evt_rx, acl_tx, acl_rx, sco_tx, sco_rx, byte_rx, byte_tx;
};
struct hci_dev_info {
  uint16_t dev_id;
  char name[8];
  bdaddr_t bdaddr;
  uint32_t flags;
  uint8_t type;
  uint8_t features[8];
  uint32_t pkt_type;
  uint32_t link_policy;
  uint32_t link_mode;
  uint16_t acl_mtu;
  uint16_t acl_pkts;
  uint16_t sco_mtu;
  uint16_t sco_pkts;
  hci_dev_stats stat;
};
static_assert(sizeof(hci_dev_info) == 92, "hci_dev_info must match the kernel ioctl");
static_assert(offsetof(hci_dev_info, flags) == 16, "HCI_UP lives in flags");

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
bool wait_status(int fd, uint16_t opcode, std::string &err, int tries) {
  for (int i = 0; i < tries; i++) {
    pollfd p{};
    p.fd = fd;
    p.events = POLLIN;
    const int pr = poll(&p, 1, 50);
    if (pr < 0) {
      if (errno == EINTR) continue;
      err = "failed";
      return false;
    }
    if (pr == 0) continue;
    uint8_t buf[260];
    const ssize_t n = read(fd, buf, sizeof buf);
    if (n <= 0) { err = "failed"; return false; }
    uint8_t st = 0xff;
    if (!event_status(buf, (size_t)n, opcode, st)) continue;
    if (st == 0) return true;
    err = st == 0x0c ? "busy" : "failed";
    return false;
  }
  err = "failed";
  return false;
}
bool write_cmd(int fd, const cz::HciCmd &cmd, std::string &err, int tries) {
  const ssize_t n = write(fd, cmd.bytes, cmd.len);
  if (n != (ssize_t)cmd.len) {
    err = cz::hci_arm_token(errno, n >= 0);
    return false;
  }
  if (cmd.len < 3) { err = "failed"; return false; }
  const uint16_t opcode = (uint16_t)(cmd.bytes[1] | (cmd.bytes[2] << 8));
  return wait_status(fd, opcode, err, tries);
}
struct Own { int fd = -1; int idx = -1; bool down = false; };
Own own;
bool dev_is_up(int fd, int idx, bool &known) {
  known = false;
  hci_dev_info di;
  memset(&di, 0, sizeof di);
  di.dev_id = (uint16_t)idx;
  if (ioctl(fd, HCIGETDEVINFO, &di) != 0) return false;
  known = true;
  return (di.flags & 1u) != 0;  // HCI_UP
}
bool wait_until_up(int fd, int idx) {
  for (int i = 0; i < 30; i++) {
    bool known = false;
    if (dev_is_up(fd, idx, known) && known) return true;
    pollfd p{};
    p.fd = fd;
    poll(&p, 1, 50);
  }
  return false;
}
void down_owned(int fd) {
  if (fd < 0 || !own.down || own.fd != fd || own.idx < 0) return;
  const int idx = own.idx;
  own = {};
  (void)ioctl(fd, HCIDEVDOWN, idx);
}
bool scan_cmds(int fd, std::string &err) {
  const cz::HciCmd params = cz::le_set_scan_params_passive();
  const cz::HciCmd enable = cz::le_set_scan_enable(true);
  return write_cmd(fd, params, err, 8) && write_cmd(fd, enable, err, 8);
}
bool set_filter(int fd, bool le_meta, std::string &err) {
  HciFilter flt{};
  flt.type_mask = 1u << 0x04;
  flt.event_mask[0] = (1u << 0x0E) | (1u << 0x0F);
  if (le_meta) flt.event_mask[1] |= 1u << (0x3E & 31);
  if (setsockopt(fd, SOL_HCI, HCI_FILTER, &flt, sizeof flt) != 0) {
    err = "filter";
    return false;
  }
  return true;
}
void fail_close(int fd, int idx, bool brought, const std::string &hci_name, const std::string &why, std::string &err) {
  std::string token = why.empty() ? "failed" : why;
  if (token.find("write") != std::string::npos) token = "failed";
  err = hci_name + " " + token;
  if (brought) {
    own.fd = fd;
    own.idx = idx;
    own.down = true;
    down_owned(fd);
  }
  if (own.fd == fd) own = {};
  if (fd >= 0) close(fd);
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
    fail_close(fd, idx, false, hci_name, "filter", err);
    return -1;
  }
  bool known = false;
  const bool was_up = dev_is_up(fd, idx, known);
  bool devup_ok = false;
  bool already = was_up;
  if (!(known && was_up)) {
    if (ioctl(fd, HCIDEVUP, idx) == 0) devup_ok = true;
    else if (errno == EALREADY) already = true;
  }
  const bool brought = hci_down_owned(known && !was_up, devup_ok, already);
  if (brought && !wait_until_up(fd, idx)) {
    fail_close(fd, idx, true, hci_name, "down", err);
    return -1;
  }
  if (brought) {
    std::string ign;
    (void)write_cmd(fd, hci_reset(), ign, 8);
  }
  std::string why;
  bool armed = false;
  for (int attempt = 0; attempt < 2 && !armed; attempt++) {
    if (attempt) usleep(100000);
    std::string ign;
    (void)write_cmd(fd, le_set_scan_enable(false), ign, 2);
    armed = scan_cmds(fd, why);
  }
  if (!armed) {
    if (why.empty()) why = brought || was_up ? "failed" : "down";
    fail_close(fd, idx, brought, hci_name, why, err);
    return -1;
  }
  if (!set_filter(fd, true, err)) {
    fail_close(fd, idx, brought, hci_name, "filter", err);
    return -1;
  }
  own.fd = fd;
  own.idx = idx;
  own.down = brought;
  err.clear();
  return fd;
}

void close_passive_hci(int fd) {
  if (fd < 0) return;
  const HciCmd off = le_set_scan_enable(false);
  (void)write(fd, off.bytes, off.len);
  down_owned(fd);
  own = {};
  close(fd);
}
}  // namespace cz
