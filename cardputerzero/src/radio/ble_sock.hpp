/* SPDX-License-Identifier: AGPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 CYD32 contributors */
#pragma once
#include <errno.h>
#include <string.h>
#include <string>
#ifndef ERFKILL
#define ERFKILL 132
#endif
namespace cz {
// Passive scan on one HCI adapter. Returns a socket or -1.
// A failure string is short ("hci2 down") and never contains "write".
int open_passive_hci(const std::string &hci_name, std::string &err);
// Disable the scan, then close. HCIDEVDOWN runs only for an adapter this
// session brought from down to up. An adapter that was already up (built-in
// hci0) stays up.
void close_passive_hci(int fd);

// Header token for a failed HCI command write. Never the word "write".
inline const char *hci_arm_token(int err, bool short_write) {
  if (short_write) return "failed";
  if (err == ENODEV || err == ENETDOWN || err == EHOSTDOWN || err == ERFKILL) return "down";
  if (err == EBUSY || err == EAGAIN || err == EWOULDBLOCK) return "busy";
  if (err == EPERM || err == EACCES) return "perm";
  return "failed";
}

// True only when we knew the adapter was down and HCIDEVUP itself succeeded.
// EALREADY means it was already up: do not HCIDEVDOWN it later.
inline bool hci_down_owned(bool knew_down, bool devup_ok, bool already_up) {
  return knew_down && devup_ok && !already_up;
}

inline bool hci_note_ok(const char *s) {
  if (!s || !s[0] || strlen(s) > 16) return false;
  return strstr(s, "write") == nullptr;
}
}  // namespace cz
