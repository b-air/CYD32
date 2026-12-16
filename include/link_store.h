// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Link keys in NVS (namespace "cyd32link"), read side. Keys only: no CSI, no
// RSSI and no frame is ever written to flash. No key is compiled in.
#pragma once
#include <stdint.h>
#include "link_proto.h"
namespace link_store {
struct Node {
  uint8_t mac[6];
  uint8_t lmk[cydlink::kKeyLen];
};
// Receiver role: install PMK plus up to kMaxNodes whitelisted nodes.
// Returns the node count (0 when unpaired); pmk is filled when count > 0.
uint8_t loadReceiver(uint8_t pmk[cydlink::kKeyLen], Node *nodes);
// Node role: the one receiver this node talks to.
bool loadNode(uint8_t peer[6], uint8_t pmk[cydlink::kKeyLen], uint8_t lmk[cydlink::kKeyLen]);
}
