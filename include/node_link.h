// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Optional node link over ESP-NOW. Every ESP-NOW call and every transmit
// power setting of the firmware lives in src/node_link.cpp (scripts/guard.sh
// enforces it). Off at boot; only a gesture on the device starts it. Own
// devices only, no third-party capture.
//
// Board-independent: no display, touch or button code here. The caller (the
// PRESENCE screen, or the headless node main) has already started the Wi-Fi
// driver and parked the scanners; node_link switches the radio to STA on the
// link channel and back.
#pragma once
#include <stdint.h>
#include "link_proto.h"
namespace node_link {
enum State : uint8_t {
  OFF = 0,
  NOT_PAIRED,     // no key in NVS: nothing sent
  TX,             // node: encrypted beats to the paired receiver
  FAILED,         // radio or crypto error (see View::err)
};
struct View {
  State st;
  uint8_t channel;
  int8_t dbm;              // transmit power actually set (node), 0 otherwise
  uint32_t sent, sendErr;  // node beats
  const char *err;         // short reason for FAILED / refused pairing
  uint8_t self[6];         // this device's link address (for the CardputerZero list)
};
State startNode();
void stop();
void loop(uint32_t now);
View view();
}
