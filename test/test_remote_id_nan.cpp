// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Host unit tests for include/remote_id_nan.h (ASTM F3411 Remote ID over
// Wi-Fi NAN Service Discovery action frames), including bounds edge cases.
// Build and run:
//   c++ -std=c++17 -Wall -Wextra -Werror -Iinclude test/test_remote_id_nan.cpp -o /tmp/t && /tmp/t
//   c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -Iinclude test/test_remote_id_nan.cpp -o /tmp/t && /tmp/t
#include <stdio.h>
#include <string.h>
#include <vector>
#include "remote_id_nan.h"

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

static void attr(Bytes &b, uint8_t id, const Bytes &data) {
  b.push_back(id);
  b.push_back((uint8_t)(data.size() & 0xFF));
  b.push_back((uint8_t)(data.size() >> 8));
  b.insert(b.end(), data.begin(), data.end());
}

static Bytes nanHeader() { return {0x04, 0x09, 0x50, 0x6F, 0x9A, 0x13}; }

// Service Descriptor Attribute: Service ID (6), instance, requestor, control.
static Bytes sda(const Bytes &sid) {
  Bytes d = sid;
  d.push_back(0x01); d.push_back(0x00); d.push_back(0x10);
  return d;
}
static const Bytes kRid = {0x88, 0x69, 0x19, 0x9D, 0x92, 0x09};

static bool run(const Bytes &b) { return hasRemoteIdNanAction(b.data(), (int)b.size()); }

int main() {
  // 1. Valid SDF, single SDA.
  Bytes v = nanHeader();
  attr(v, 0x03, sda(kRid));
  CHECK(run(v));

  // 2. Valid SDF with several preceding attributes (Master Indication 0x00,
  //    Cluster 0x01, another service with a different Service ID).
  Bytes m = nanHeader();
  attr(m, 0x00, {0x11, 0x22, 0x03});
  attr(m, 0x01, Bytes(13, 0x5A));
  attr(m, 0x03, sda({0x01, 0x02, 0x03, 0x04, 0x05, 0x06}));
  attr(m, 0x03, sda(kRid));
  attr(m, 0x10, {0x00});
  CHECK(run(m));

  // 3. Zero-length attribute before the SDA is skipped, no stall.
  Bytes z = nanHeader();
  attr(z, 0x02, {});
  attr(z, 0x03, sda(kRid));
  CHECK(run(z));

  // 4. SDA with a long Service Info field after the fixed part.
  Bytes li = nanHeader();
  Bytes d = sda(kRid);
  d.insert(d.end(), 40, 0xAB);
  attr(li, 0x03, d);
  CHECK(run(li));

  // 5. Trailing bytes after the last attribute are harmless.
  Bytes tb = v;
  tb.push_back(0x03); tb.push_back(0x09);
  CHECK(run(tb));

  // 6. Wrong category / action / OUI / OUI type.
  for (int i = 0; i < 6; i++) {
    Bytes w = v;
    w[(size_t)i] ^= 0x01;
    CHECK(!run(w));
  }
  Bytes beaconVendor = v;  // Remote ID beacon OUI FA:0B:BC is not a NAN SDF
  beaconVendor[2] = 0xFA; beaconVendor[3] = 0x0B; beaconVendor[4] = 0xBC;
  CHECK(!run(beaconVendor));

  // 7. Right NAN SDF, wrong Service ID (one byte off, and all zero).
  Bytes ws = nanHeader();
  Bytes bad = kRid; bad[5] ^= 0x01;
  attr(ws, 0x03, sda(bad));
  CHECK(!run(ws));
  Bytes zs = nanHeader();
  attr(zs, 0x03, sda(Bytes(6, 0x00)));
  CHECK(!run(zs));

  // 8. Service ID present but under another attribute ID.
  Bytes wa = nanHeader();
  attr(wa, 0x04, sda(kRid));
  CHECK(!run(wa));

  // 9. SDA declaring fewer than 6 bytes, even if the following bytes look right.
  Bytes sh = nanHeader();
  sh.push_back(0x03); sh.push_back(0x05); sh.push_back(0x00);
  sh.insert(sh.end(), kRid.begin(), kRid.end());
  CHECK(!run(sh));

  // 10. Truncated headers: every prefix shorter than the full frame.
  for (size_t n = 0; n < v.size(); n++) CHECK(!hasRemoteIdNanAction(v.data(), (int)n));
  CHECK(run(v));

  // 11. Attribute length runs past the body: the SDA bytes are there but the
  //     declared length is too long, so the attribute is rejected.
  Bytes over = nanHeader();
  attr(over, 0x03, sda(kRid));
  over[7] = (uint8_t)(over[7] + 1);
  CHECK(!run(over));

  // 12. attrLen = 0xFFFF must not wrap or read past the body.
  Bytes big = nanHeader();
  big.push_back(0x03); big.push_back(0xFF); big.push_back(0xFF);
  big.insert(big.end(), sda(kRid).begin(), sda(kRid).end());
  CHECK(!run(big));
  Bytes big2 = nanHeader();
  big2.push_back(0x00); big2.push_back(0xFF); big2.push_back(0xFF);
  attr(big2, 0x03, sda(kRid));
  CHECK(!run(big2));
  // Length 0xFF00-ish with a high byte only.
  Bytes big3 = nanHeader();
  big3.push_back(0x03); big3.push_back(0x00); big3.push_back(0xFF);
  big3.insert(big3.end(), sda(kRid).begin(), sda(kRid).end());
  CHECK(!run(big3));

  // 13. Truncated attribute header (1 or 2 bytes left).
  Bytes th = nanHeader();
  th.push_back(0x03);
  CHECK(!run(th));
  th.push_back(0x09);
  CHECK(!run(th));

  // 14. Null pointer, zero and negative lengths.
  CHECK(!hasRemoteIdNanAction(nullptr, 0));
  CHECK(!hasRemoteIdNanAction(nullptr, 64));
  CHECK(!hasRemoteIdNanAction(v.data(), 0));
  CHECK(!hasRemoteIdNanAction(v.data(), -1));
  CHECK(!hasRemoteIdNanAction(v.data(), -2147483647 - 1));

  // 15. Header only, no attribute.
  CHECK(!run(nanHeader()));

  // 16. Exact-size heap buffer: ASan catches any over-read.
  {
    uint8_t *exact = new uint8_t[v.size()];
    memcpy(exact, v.data(), v.size());
    CHECK(hasRemoteIdNanAction(exact, (int)v.size()));
    for (size_t n = 0; n < v.size(); n++) CHECK(!hasRemoteIdNanAction(exact, (int)n));
    delete[] exact;
  }

  printf("%d checks, %d failures\n", checks, fails);
  return fails ? 1 : 0;
}
