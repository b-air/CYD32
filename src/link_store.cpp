// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "link_store.h"
#include "link_crypto.h"
#include <Preferences.h>
#include <string.h>

namespace {
constexpr const char *kNs = "cyd32link";
using cydlink::kKeyLen;
bool readBlob(Preferences &p, const char *k, void *out, size_t n) {
  return p.isKey(k) && p.getBytesLength(k) == n && p.getBytes(k, out, n) == n;
}
}  // namespace

namespace link_store {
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
