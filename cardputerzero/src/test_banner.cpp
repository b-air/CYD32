// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Banner overflow and SKIM tests with the real detection table.
#include <stdio.h>
#include <string.h>
#include <Arduino.h>
#include "detections.h"
#include "privacy.h"
#include "priority_banner.h"
#include "signatures.h"

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static const uint8_t *macOf(int i) {
  static uint8_t mac[6] = {0x00, 0x11, 0x22, 0x44, 0x55, 0x00};
  mac[5] = (uint8_t)i;
  return mac;
}
static void see(int i) { det::report(det::BLE, macOf(i), -50, 0, 0, sig::TRK); }

static void drain(banner::Queue &q) {
  det::BannerEvt ev[det::kBannerRing];
  const int n = det::pollBanners(ev, det::kBannerRing);
  for (int i = 0; i < n; i++) {
    if (!q.push(banner::Event{ev[i].id, ev[i].ms, ev[i].kind, ev[i].badges, ev[i].maker}))
      det::deferBanner(ev[i].id);
  }
}

int main() {
  privacy::begin();
  det::begin();
  det::BannerEvt ev[det::kBannerRing];

  // 20 devices between two refreshes: the first 16 are kept, the other four
  // are announced when they are heard again after the buffer is drained.
  for (int i = 0; i < 20; i++) see(i);
  CHECK(det::pollBanners(ev, det::kBannerRing) == 16);
  for (int i = 0; i < 16; i++) CHECK(ev[i].id == privacy::macId(macOf(i)));
  for (int i = 0; i < 20; i++) see(i);
  int n = det::pollBanners(ev, det::kBannerRing);
  CHECK(n == 4);
  if (n == 4)
    for (int i = 0; i < 4; i++) CHECK(ev[i].id == privacy::macId(macOf(16 + i)));
  for (int i = 0; i < 20; i++) see(i);
  CHECK(det::pollBanners(ev, det::kBannerRing) == 0);

  // The UI queue is full: rejected devices are retried and grouped later.
  det::begin();
  banner::Queue q;
  const uint32_t t0 = millis();
  q.reset(t0, true);
  for (int round = 0; round < 2; round++) {
    for (int i = round * 10; i < round * 10 + 10; i++) see(i);
    drain(q);
  }
  CHECK(q.pendingCount() == 16);
  CHECK(q.tick(t0 + banner::kBootGraceMs, false));
  CHECK(strcmp(q.view().title, "16 new signals nearby") == 0);
  for (int i = 0; i < 20; i++) see(i);
  drain(q);
  CHECK(q.pendingCount() == 4);
  CHECK(!q.tick(t0 + banner::kBootGraceMs + 1000, false));
  for (int i = 16; i < 20; i++) see(i);
  const uint32_t t1 = t0 + banner::kBootGraceMs + banner::kDurationMs;
  CHECK(q.tick(t1, false));
  CHECK(!q.tick(t1 + banner::kCooldownMs - 1, false));
  for (int i = 16; i < 20; i++) see(i);
  CHECK(q.tick(t1 + banner::kCooldownMs, false));
  CHECK(strcmp(q.view().title, "4 new signals nearby") == 0);

  // Reliable evidence keeps its banner in both packet orders when SKIM arrives separately.
  const uint16_t trk = 0xFD5A, spp = 0x1101;
  uint8_t maker = 0;
  const uint8_t reliable = sig::ble(nullptr, 0, &trk, 1, "HC-05", nullptr, false, &maker);
  const uint8_t skimOnly = sig::ble(nullptr, 0, &spp, 1, "HC-05");
  for (int order = 0; order < 3; order++) {
    det::begin();
    const uint8_t mac[6] = {0x00, 0x11, 0x22, 0x44, 0x66, 0x01};
    if (order == 0) det::report(det::BLE, mac, -50, 0, 0, reliable, maker);
    if (order == 1) {
      det::report(det::BLE, mac, -50, 0, 0, skimOnly);
      CHECK(det::pollBanners(ev, det::kBannerRing) == 0);
      det::report(det::BLE, mac, -50, 0, 0, sig::TRK);
    }
    if (order == 2) {
      det::report(det::BLE, mac, -50, 0, 0, sig::TRK);
      CHECK(det::pollBanners(ev, det::kBannerRing) == 1);
      det::report(det::BLE, mac, -50, 0, 0, skimOnly);
    }
    n = det::pollBanners(ev, det::kBannerRing);
    CHECK(n == (order == 2 ? 0 : 1));
    det::Entry ents[4]{};
    CHECK(det::snapshot(ents, 4) == 1);
    CHECK(banner::isEligible(ents[0]));
    CHECK((ents[0].badges & sig::SKIM) != 0);
    int8_t dbm = 0;
    CHECK(!det::beepFollows(ents[0], false) && !det::beepFollows(ents[0], true));
    CHECK(!det::beepTarget(det::CAT_ALL, false, 0, dbm));
    CHECK(!det::beepTarget(det::CAT_ALL, true, ents[0].id, dbm));
  }
  printf("banner test: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
