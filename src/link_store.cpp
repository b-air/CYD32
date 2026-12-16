// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "link_store.h"
#include "link_crypto.h"
#include <Preferences.h>
#include <string.h>

namespace {
constexpr const char *kNs = "cyd32link";
using cydlink::kKeyLen;
using cydlink::kMaxNodes;
bool readBlob(Preferences &p, const char *k, void *out, size_t n) {
  return p.isKey(k) && p.getBytesLength(k) == n && p.getBytes(k, out, n) == n;
}
}  // namespace

namespace link_store {
uint8_t loadReceiver(uint8_t pmk[kKeyLen], Node *nodes) {
  Preferences p;
  if (!p.begin(kNs, true)) return 0;
  uint8_t n = 0;
  Node tmp[kMaxNodes];
  if (readBlob(p, "rxpmk", pmk, kKeyLen) && p.isKey("rxnodes")) {
    const size_t len = p.getBytesLength("rxnodes");
    if (len && len % sizeof(Node) == 0 && len <= sizeof tmp && p.getBytes("rxnodes", tmp, len) == len) {
      n = (uint8_t)(len / sizeof(Node));
      memcpy(nodes, tmp, len);
    }
  }
  p.end();
  link_crypto::wipe(tmp, sizeof tmp);
  if (!n) link_crypto::wipe(pmk, kKeyLen);
  return n;
}
bool loadNode(uint8_t peer[6], uint8_t pmk[kKeyLen], uint8_t lmk[kKeyLen]) {
  Preferences p;
  if (!p.begin(kNs, true)) return false;
  const bool ok = readBlob(p, "ndpeer", peer, 6) && readBlob(p, "ndpmk", pmk, kKeyLen) && readBlob(p, "ndlmk", lmk, kKeyLen);
  p.end();
  if (!ok) {
    link_crypto::wipe(pmk, kKeyLen);
    link_crypto::wipe(lmk, kKeyLen);
  }
  return ok;
}
bool readReceiverPmk(uint8_t pmk[kKeyLen]) {
  Preferences p;
  if (!p.begin(kNs, true)) return false;
  const bool ok = readBlob(p, "rxpmk", pmk, kKeyLen);
  p.end();
  return ok;
}
bool keepReceiverPmk(const uint8_t pmk[kKeyLen]) {
  Preferences p;
  if (!p.begin(kNs, false)) return false;
  uint8_t cur[kKeyLen];
  bool ok = readBlob(p, "rxpmk", cur, kKeyLen);
  if (ok) ok = link_crypto::equal(cur, pmk, kKeyLen);  // never overwrite the install PMK
  else ok = p.putBytes("rxpmk", pmk, kKeyLen) == kKeyLen;
  link_crypto::wipe(cur, sizeof cur);
  p.end();
  return ok;
}
bool addNode(const uint8_t mac[6], const uint8_t lmk[kKeyLen]) {
  Preferences p;
  if (!p.begin(kNs, false)) return false;
  Node list[kMaxNodes];
  uint8_t n = 0;
  if (p.isKey("rxnodes")) {
    const size_t len = p.getBytesLength("rxnodes");
    if (len % sizeof(Node) == 0 && len <= sizeof list && p.getBytes("rxnodes", list, len) == len) n = (uint8_t)(len / sizeof(Node));
  }
  uint8_t at = n;
  for (uint8_t i = 0; i < n; i++)
    if (memcmp(list[i].mac, mac, 6) == 0) at = i;
  bool ok = at < kMaxNodes;
  if (ok) {
    memcpy(list[at].mac, mac, 6);
    memcpy(list[at].lmk, lmk, kKeyLen);
    if (at == n) n++;
    ok = p.putBytes("rxnodes", list, n * sizeof(Node)) == n * sizeof(Node);
  }
  p.end();
  link_crypto::wipe(list, sizeof list);
  return ok;
}
bool saveNode(const uint8_t peer[6], const uint8_t pmk[kKeyLen], const uint8_t lmk[kKeyLen]) {
  Preferences p;
  if (!p.begin(kNs, false)) return false;
  const bool ok = p.putBytes("ndpeer", peer, 6) == 6 && p.putBytes("ndpmk", pmk, kKeyLen) == kKeyLen &&
                  p.putBytes("ndlmk", lmk, kKeyLen) == kKeyLen;
  p.end();
  return ok;
}
bool wipe() {
  Preferences p;
  if (!p.begin(kNs, false)) return false;
  const bool ok = p.clear();
  p.end();
  return ok;
}
}
