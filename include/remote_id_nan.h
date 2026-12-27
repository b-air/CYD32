// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// ASTM F3411 Remote ID over Wi-Fi NAN: OpenDroneID carried in a NAN Service
// Discovery Frame, which is an 802.11 Management Action frame. Pure, read-only
// parser shared by the ESP32 scanner (src/scanner.cpp) and the CardputerZero
// port (cardputerzero/src/radio/mgmt.cpp). No allocation, no copy.
#pragma once
#include <stdint.h>

// body: first byte after the 24-byte 802.11 management header (the Action
// body), FCS already excluded. len: number of body bytes available.
// Returns true only when the frame is a Public Action / Vendor Specific frame
// from the Wi-Fi Alliance (OUI 50:6F:9A, OUI type 0x13 = NAN SDF) and one of
// its NAN attributes is a Service Descriptor Attribute (ID 0x03) whose 6-byte
// Service ID is 0x88, 0x69, 0x19, 0x9D, 0x92, 0x09 = SHA-256("org.opendroneid.remoteid")[0..6).
// Every read is bounds-checked; a null pointer, a short or truncated body, or
// an attribute length that runs past the body returns false. Never reads
// outside [body, body + len).
inline bool hasRemoteIdNanAction(const uint8_t *body, int len) {
  if (body == nullptr || len < 6) return false;
  if (body[0] != 0x04 || body[1] != 0x09) return false;                          // Public Action, Vendor Specific
  if (body[2] != 0x50 || body[3] != 0x6F || body[4] != 0x9A || body[5] != 0x13) return false;  // WFA NAN SDF
  static const uint8_t kOpenDroneId[6] = {0x88, 0x69, 0x19, 0x9D, 0x92, 0x09};
  int p = 6;
  // NAN attribute: 1-byte ID, 2-byte little-endian length, then the data.
  while (len - p >= 3) {  // p <= len here, so len - p does not underflow
    const int attrLen = (int)body[p + 1] | ((int)body[p + 2] << 8);  // 0..65535
    const int avail = len - p - 3;                                  // >= 0
    if (attrLen > avail) break;  // truncated attribute: stop, nothing past the body is read
    if (body[p] == 0x03 && attrLen >= 6) {
      const uint8_t *sid = body + p + 3;
      bool same = true;
      for (int i = 0; i < 6; i++) same = same && sid[i] == kOpenDroneId[i];
      if (same) return true;
    }
    p += 3 + attrLen;  // attrLen >= 0, so p strictly grows and stays <= len
  }
  return false;
}
