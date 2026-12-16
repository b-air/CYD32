// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Optional node link (ESP-NOW). Off by default; own devices only, no
// third-party capture. Constants and frame layouts shared by every board
// (CYD, StopWatch, headless ESP32-C5 node). No Arduino or UI dependency.
#pragma once
#include <stddef.h>
#include <stdint.h>
// Optional, git-ignored overrides (see include/secrets.h.example). Keys are
// never configured here: they are generated on the device and kept in NVS.
#if defined(__has_include)
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#endif
#ifndef CYD32_LINK_CHANNEL
#define CYD32_LINK_CHANNEL 6
#endif
#ifndef CYD32_NODE_TX_DBM
#define CYD32_NODE_TX_DBM 8
#endif
namespace cydlink {
// 2.4 GHz, EU channels 1-13 only (also on the dual-band ESP32-C5).
constexpr uint8_t kChannel = CYD32_LINK_CHANNEL;
static_assert(kChannel >= 1 && kChannel <= 13, "link channel must be an EU 2.4 GHz channel (1-13)");
// Node transmit power, dBm. Hard cap 20 dBm (EU EIRP limit); default 8 dBm.
constexpr int8_t kTxDbmCap = 20;
constexpr int8_t kTxDbm = CYD32_NODE_TX_DBM;
static_assert(kTxDbm >= 2 && kTxDbm <= kTxDbmCap, "node TX power must stay within 2..20 dBm");
constexpr uint8_t kMaxNodes = 4;       // whitelist size on a receiver
constexpr uint32_t kTxPeriodMs = 50;   // node: 20 frames per second
constexpr uint32_t kFreshMs = 1000;    // receiver: a link is live if authenticated within 1 s
constexpr uint32_t kPairWindowMs = 30000;
constexpr uint32_t kPairHelloMs = 300;
constexpr size_t kKeyLen = 16;         // ESP-NOW PMK / LMK length
constexpr size_t kTagLen = 8;          // truncated HMAC-SHA256 on each node frame
enum Role : uint8_t { ROLE_NONE = 0, ROLE_RECEIVER = 1, ROLE_NODE = 2 };
// Node heartbeat, unicast, ESP-NOW encrypted (CCMP) and HMAC-tagged.
struct __attribute__((packed)) Beat {
  char magic[4];          // "CYN1"
  uint32_t epoch;         // node start counter, kept in NVS (+1 per start)
  uint32_t seq;           // strictly increasing within an epoch
  uint8_t tag[kTagLen];   // HMAC-SHA256(LMK, magic || epoch || seq), truncated
};
static_assert(sizeof(Beat) == 20, "Beat layout");
// Pairing frames: broadcast, unencrypted, only inside a 30 s window opened by
// a gesture. Public keys only (X25519); the key material never travels in clear.
// Commit then reveal: each side first sends Commit = HMAC("CYD32-COMMIT", pub)
// and sends its Hello (pub) only after it holds the other side's Commit, so an
// active attacker cannot pick a key that matches a 6-digit code it already knows.
constexpr uint8_t kPairVer = 2;
struct __attribute__((packed)) Commit {
  char magic[6];          // "CYD32C"
  uint8_t ver;            // kPairVer
  uint8_t role;           // Role of the sender
  uint8_t hash[32];       // HMAC-SHA256("CYD32-COMMIT", pub)
};
static_assert(sizeof(Commit) == 40, "Commit layout");
struct __attribute__((packed)) Hello {
  char magic[6];          // "CYD32P"
  uint8_t ver;            // kPairVer
  uint8_t role;           // Role of the sender
  uint8_t pub[32];        // ephemeral X25519 public key
};
static_assert(sizeof(Hello) == 40, "Hello layout");
struct __attribute__((packed)) KeyMsg {
  char magic[6];          // "CYD32K"
  uint8_t ver;            // 1
  uint8_t role;           // ROLE_RECEIVER
  uint8_t dst[6];         // node address
  uint8_t wrapped[kKeyLen];  // receiver PMK XOR HMAC(shared, "WRAP" || transcript)
  uint8_t tag[16];        // HMAC(shared, "TAG" || transcript || wrapped), truncated
};
static_assert(sizeof(KeyMsg) == 46, "KeyMsg layout");
}
