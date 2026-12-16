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
}
