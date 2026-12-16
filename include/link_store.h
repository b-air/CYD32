// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Link keys and anti-replay epochs in NVS (namespace "cyd32link"). No CSI, no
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
// Anti-replay epochs (counters only, no radio data). Node: read, +1 and write
// before the first beat of every start. Receiver: last accepted epoch of each
// whitelisted node, same order as the list; written only when one changes.
bool nextEpoch(uint32_t &epoch);
void loadEpochs(uint32_t *epochs, uint8_t n);
bool saveEpochs(const uint32_t *epochs, uint8_t n);
}
