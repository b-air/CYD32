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
  NOT_PAIRED,     // node or receiver asked, but no key in NVS: nothing sent
  TX,             // node: encrypted beats to the paired receiver
  RX,             // receiver: whitelisted nodes only (only link-layer ACKs go out)
  FAILED,         // radio or crypto error (see View::err)
};
struct View {
  State st;
  uint8_t channel;
  int8_t dbm;              // transmit power actually set (node), 0 otherwise
  uint8_t nodes;           // receiver: whitelisted nodes loaded
  uint32_t sent, sendErr;  // node beats
  const char *err;         // short reason for FAILED / refused pairing
  uint8_t self[6];         // this device's link address (for the CardputerZero list)
};
State startNode();
State startReceiver();
void stop();
void loop(uint32_t now);
View view();
// Receiver whitelist lookup, safe from the Wi-Fi task. -1 when the address is
// not a paired node (or the receiver is not running).
int whitelistIndex(const uint8_t mac[6]);
// An authenticated (decrypted and HMAC-checked) beat arrived from node idx
// within cydlink::kFreshMs.
bool linkFresh(int idx, uint32_t now);
}
