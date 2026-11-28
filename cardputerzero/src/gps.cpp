// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Presence and a one-shot NMEA peek. The Bluetooth HCI UART is never opened.
// Candidates are CYD32_GPS_DEV, USB serial nodes, and a tty whose name contains
// "grove". ttyAMA*/ttyS* are skipped unless the environment names them, because
// on this board those nodes are the CYW43439 HCI transport or the console.
#include "gps.hpp"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <string>
namespace {
bool bt_uart(const char *node) {
  const char *base = strrchr(node, '/');
  base = base ? base + 1 : node;
  DIR *d = opendir("/sys/class/bluetooth");
  if (!d) return false;
  bool hit = false;
  while (dirent *e = readdir(d)) {
    if (strncmp(e->d_name, "hci", 3) != 0) continue;
    std::string path = std::string("/sys/class/bluetooth/") + e->d_name + "/device";
    char link[512];
    const ssize_t n = readlink(path.c_str(), link, sizeof link - 1);
    if (n <= 0) continue;
    link[n] = 0;
    if (strstr(link, base)) { hit = true; break; }
  }
  closedir(d);
  return hit;
}
bool peek_nmea(const char *node, GpsView &out) {
  if (bt_uart(node)) return false;
  const int fd = open(node, O_RDONLY | O_NOCTTY | O_NONBLOCK);
  if (fd < 0) {
    out = {errno == EACCES ? "unreadable" : "absent"};
    return true;
  }
  termios tio{};
  if (tcgetattr(fd, &tio) == 0) {
    cfmakeraw(&tio);
    cfsetispeed(&tio, B9600);
    cfsetospeed(&tio, B9600);
    tio.c_cflag |= CLOCAL | CREAD;
    tcsetattr(fd, TCSANOW, &tio);
  }
  pollfd p{fd, POLLIN, 0};
  char buf[256];
  std::string got;
  const int pr = poll(&p, 1, 40);
  if (pr > 0) {
    const ssize_t n = read(fd, buf, sizeof buf);
    if (n > 0) got.assign(buf, buf + n);
  }
  close(fd);
  if (got.find("$GP") == std::string::npos && got.find("$GN") == std::string::npos && got.find("$GL") == std::string::npos) {
    out = {"no-nmea"};
    return true;
  }
  const auto gga = got.find("GGA");
  if (gga != std::string::npos) {
    int commas = 0;
    for (size_t i = gga; i < got.size(); i++) {
      if (got[i] == ',') commas++;
      if (commas == 6 && i + 1 < got.size() && got[i + 1] >= '1' && got[i + 1] <= '5') {
        out = {"fix"};
        return true;
      }
      if (got[i] == '\n') break;
    }
  }
  out = {"nmea"};
  return true;
}
}  // namespace

GpsView gps_view() {
  GpsView out{"absent"};
  if (const char *e = getenv("CYD32_GPS_DEV")) {
    if (*e && access(e, F_OK) == 0 && peek_nmea(e, out)) return out;
  }
  const char *fixed[] = {"/dev/ttyUSB0", "/dev/ttyUSB1", "/dev/ttyACM0", "/dev/ttyACM1"};
  for (const char *n : fixed) {
    if (access(n, F_OK) != 0) continue;
    if (peek_nmea(n, out)) return out;
  }
  DIR *d = opendir("/dev");
  if (!d) return out;
  while (dirent *e = readdir(d)) {
    if (!strstr(e->d_name, "grove")) continue;
    std::string path = std::string("/dev/") + e->d_name;
    if (peek_nmea(path.c_str(), out)) { closedir(d); return out; }
  }
  closedir(d);
  return out;
}
