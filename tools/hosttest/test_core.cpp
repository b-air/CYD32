// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Host tests for the pure logic shared by both targets: indicative bearing
// (FNV-1a), RSSI smoothing / radius, the 3-minute creature window, creature
// size rules and PET (forget the 25 oldest), the display categories
// (det::inCat, TAGGED), the proximity beep cadence and the badge signatures.
// No Arduino, no ESP-IDF.
// Run: tools/hosttest/run.sh
#include <stdio.h>
#include <string.h>
#include "bearing.h"
#include "creature_rules.h"
#include "detections.h"
#include "prox_beep.h"
#include "recent_window.h"
#include "cyd32_sonar_theme.h"
#include "rssi_track.h"
#include "signatures.h"
#include "priority_banner.h"

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static void testBearing() {
  // Published FNV-1a 32-bit vectors.
  CHECK(bearing::fnv1a((const uint8_t *)"", 0) == 0x811C9DC5u);
  CHECK(bearing::fnv1a((const uint8_t *)"a", 1) == 0xE40C292Cu);
  CHECK(bearing::fnv1a((const uint8_t *)"foobar", 6) == 0xBF9CF968u);
  const uint8_t m1[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
  const uint8_t m2[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x56};
  // Deterministic, unsalted: same input, same output, every call / device.
  CHECK(bearing::fromMac(m1) == bearing::fromMac(m1));
  CHECK(bearing::fromMac(m1) < 360);
  CHECK(bearing::fromMac(m1) != bearing::fromMac(m2));
  const uint32_t h = bearing::fnv1a(m1, 6);
  CHECK(bearing::fromMac(m1) == (uint16_t)(((uint64_t)h * 360u) >> 32));
  // Spread: 36 x 10-degree buckets over 3600 addresses, none empty or > 3x mean.
  int bucket[36] = {0};
  for (int i = 0; i < 3600; i++) {
    const uint8_t m[6] = {0x3c, 0x22, 0xfb, (uint8_t)(i >> 8), (uint8_t)i, 0x10};
    bucket[bearing::fromMac(m) / 10]++;
  }
  for (int b : bucket) CHECK(b > 0 && b < 300);
  const uint8_t la[6] = {0x02, 0, 0, 0, 0, 1}, ua[6] = {0x00, 0, 0, 0, 0, 1};
  CHECK(bearing::isRandomized(la) && !bearing::isRandomized(ua));
}

static void testRssi() {
  int16_t q = rssi::emaStep(0, true, -70);
  CHECK(rssi::fromQ4(q) == -70);
  q = rssi::emaStep(q, false, -50);  // stronger: fast attack (10/16)
  CHECK(rssi::fromQ4(q) <= -57 && rssi::fromQ4(q) >= -58);
  const int16_t q2 = rssi::emaStep(q, false, -90);  // weaker: slow decay (5/16)
  CHECK(rssi::fromQ4(q2) > -70);
  // Converges to a steady value.
  int16_t s = rssi::emaStep(0, true, -80);
  for (int i = 0; i < 40; i++) s = rssi::emaStep(s, false, -60);
  CHECK(rssi::fromQ4(s) == -60);
  // StopWatch sonar rim 196: -50 / -65 / -80 / -95 dBm are rings 49 / 98 / 147 / the rim.
  CHECK(sw_sonar_ring_r[0] == 49 && sw_sonar_ring_r[1] == 98 && sw_sonar_ring_r[2] == 147 && sw_sonar_ring_r[3] == 196);
  CHECK(SW_CROSS_R == sw_sonar_ring_r[2]);
  CHECK(SW_LABEL_R == 207 && SW_SAFE_R - 3 == 226);
  CHECK(rssi::radius(-50, sw_sonar_ring_r[3], 0, 999) == sw_sonar_ring_r[0]);
  CHECK(rssi::radius(-65, sw_sonar_ring_r[3], 0, 999) == sw_sonar_ring_r[1]);
  CHECK(rssi::radius(-80, sw_sonar_ring_r[3], 0, 999) == sw_sonar_ring_r[2]);
  CHECK(rssi::radius(-95, sw_sonar_ring_r[3], 0, 999) == sw_sonar_ring_r[3]);
  CHECK(rssi::radius(-42, 196, 0, 999) == 22);  // VERY CLOSE: rim * 7 / 60
  CHECK(SW_WARD_RSSI_R(-40) == 49 && SW_WARD_RSSI_R(-55) == 98 && SW_WARD_RSSI_R(-70) == 147 && SW_WARD_RSSI_R(-85) == 196);
  // The same linear map on the previous 184 px rim, and a clamp.
  CHECK(rssi::radius(-50, 184, 0, 999) == 46);
  CHECK(rssi::radius(-65, 184, 0, 999) == 92);
  CHECK(rssi::radius(-80, 184, 0, 999) == 138);
  CHECK(rssi::radius(-95, 184, 0, 999) == 184);
  CHECK(rssi::radius(-30, 184, 6, 999) == 6);    // clamped
  CHECK(rssi::radius(-120, 72, 0, 70) == 70);    // clamped (CYD)
  CHECK(strcmp(rssi::zone(-40), "VERY CLOSE") == 0);
  CHECK(strcmp(rssi::zone(-48), "CLOSE") == 0);
  CHECK(strcmp(rssi::zone(-90), "FAR") == 0);
}

static void testWindowAndCreature() {
  static RecentWindow<192> w;
  w.clear();
  const uint32_t W = creature_rules::kWindowMs;
  CHECK(w.count(0, W) == 0);
  CHECK(creature_rules::sizeFor(0, false) == 0);   // egg
  w.add(1, 1000);
  CHECK(creature_rules::sizeFor((uint16_t)w.count(1000, W), false) == 1);  // hatch at 1
  for (uint32_t i = 2; i <= 30; i++) w.add(i, 1000 + i);
  CHECK(w.count(2000, W) == 30);
  CHECK(creature_rules::sizeFor(30, true) == 2);
  w.add(5, 5000);  // same id again: still 30 distinct
  CHECK(w.count(5000, W) == 30);
  for (uint32_t i = 31; i <= 60; i++) w.add(i, 6000);
  CHECK(creature_rules::sizeFor((uint16_t)w.count(6000, W), true) == 3);
  for (uint32_t i = 61; i <= 120; i++) w.add(i, 7000);
  CHECK(creature_rules::sizeFor((uint16_t)w.count(7000, W), true) == 4);
  // Sliding: 3 minutes later only the ids refreshed after t = 7000 - ... remain.
  CHECK(w.count(1000 + W + 100, W) == 120 - 30 + 1);  // ids 1..30 (except 5) left the window
  CHECK(w.count(7000 + W, W) == 0);
  CHECK(creature_rules::sizeFor(0, true) == 1);     // shrinks, never back to an egg
  CHECK(creature_rules::sizeFor(45, true) == 2);    // shrink 4 -> 2
  CHECK(creature_rules::nextAt(0) == 1 && creature_rules::nextAt(1) == 30 && creature_rules::nextAt(3) == 120 &&
        creature_rules::nextAt(4) == 0);
  CHECK(creature_rules::floorAt(2) == 30 && creature_rules::floorAt(4) == 120);
  // Bounded: a flood of 1000 ids keeps 192 slots, the oldest evicted.
  static RecentWindow<192> f;
  f.clear();
  for (uint32_t i = 0; i < 1000; i++) f.add(1000 + i, 10000 + i);
  CHECK(f.count(11000, W) == 192);
  CHECK(RecentWindow<192>::capacity() == 192);
}

// PET: forget the 25 oldest devices of the 3-minute window, size recomputed
// at once, never back to the egg.
static void testPet() {
  const uint32_t W = creature_rules::kWindowMs;
  const int K = creature_rules::kPetForget;
  CHECK(K == 25);
  static RecentWindow<192> w;
  // 130 devices, id i last seen at t = 1000 + i: size 4.
  w.clear();
  for (uint32_t i = 1; i <= 130; i++) w.add(i, 1000 + i);
  uint32_t now = 2000;
  CHECK(w.count(now, W) == 130);
  CHECK(creature_rules::sizeFor((uint16_t)w.count(now, W), true) == 4);
  CHECK(w.evictOldest(K, now, W) == 25);
  CHECK(w.count(now, W) == 105);
  CHECK(creature_rules::sizeFor((uint16_t)w.count(now, W), true) == 3);  // 4 -> 3 immediately
  // The oldest were removed: ids 1..25 are gone, 26 is still there (re-adding
  // 26 does not raise the count, re-adding 1 does).
  w.add(26, now);
  CHECK(w.count(now, W) == 105);
  w.add(1, now);
  CHECK(w.count(now, W) == 106);
  // Fewer than 25 devices: all of them are forgotten, but a hatched creature
  // stays at size 1 (never an egg again).
  w.clear();
  for (uint32_t i = 1; i <= 10; i++) w.add(i, 1000 + i);
  CHECK(w.evictOldest(K, now, W) == 10);
  CHECK(w.count(now, W) == 0);
  CHECK(creature_rules::sizeFor(0, true) == 1);
  // Exactly 25: all gone.
  w.clear();
  for (uint32_t i = 1; i <= 25; i++) w.add(i, 1000 + i);
  CHECK(w.evictOldest(K, now, W) == 25 && w.count(now, W) == 0);
  // Entries that already left the window are not part of the 25.
  w.clear();
  for (uint32_t i = 1; i <= 20; i++) w.add(i, 1000);           // expired at now2
  for (uint32_t i = 21; i <= 60; i++) w.add(i, 200000 + i);    // 40 in the window
  const uint32_t now2 = 200100;  // ids 1..20 are 199100 ms old: out of the window
  CHECK(w.count(now2, W) == 40);
  CHECK(w.evictOldest(K, now2, W) == 25);
  CHECK(w.count(now2, W) == 15);
  // Empty window: nothing to forget.
  w.clear();
  CHECK(w.evictOldest(K, now, W) == 0);
  // Size 2 -> 1 at once (35 devices -> 10).
  for (uint32_t i = 1; i <= 35; i++) w.add(i, 1000 + i);
  CHECK(creature_rules::sizeFor((uint16_t)w.count(now, W), true) == 2);
  w.evictOldest(K, now, W);
  CHECK(creature_rules::sizeFor((uint16_t)w.count(now, W), true) == 1);
}

// One display category at a time (sonar modes, dashboard TAGGED list).
static void testCategories() {
  det::Entry e{};
  e.kind = det::WIFI;
  // A probe request is Wi-Fi but not an access point: ALL only, never WIFI.
  CHECK(det::inCat(e, det::CAT_ALL) && !det::inCat(e, det::CAT_WIFI));
  e.traits = det::traitBit(det::AP);
  CHECK(det::inCat(e, det::CAT_WIFI) && det::isAccessPoint(e));
  CHECK(!det::inCat(e, det::CAT_BLE) && !det::inCat(e, det::CAT_RID) && !det::inCat(e, det::CAT_FLOCK));
  CHECK(!det::isTagged(e));
  e.badges = sig::FLOCK;
  CHECK(det::inCat(e, det::CAT_FLOCK) && !det::inCat(e, det::CAT_TRK) && !det::inCat(e, det::CAT_META));
  CHECK(det::isTagged(e));
  e.kind = det::BLE;
  e.badges = sig::TRK | sig::RANDOM_ADDR;
  CHECK(det::inCat(e, det::CAT_BLE) && det::inCat(e, det::CAT_TRK) && !det::inCat(e, det::CAT_WIFI));
  CHECK(det::isTagged(e));
  e.badges = sig::META;
  CHECK(det::inCat(e, det::CAT_META) && det::isTagged(e));
  e.badges = sig::RANDOM_ADDR;  // RND alone is not a tag
  CHECK(!det::isTagged(e) && !det::inCat(e, det::CAT_TRK));
  e.kind = det::DRONE;
  e.badges = 0;
  CHECK(det::inCat(e, det::CAT_RID) && det::inCat(e, det::CAT_ALL) && !det::inCat(e, det::CAT_WIFI));
  CHECK(!det::isTagged(e));
  CHECK(!det::inCat(e, det::CAT_COUNT));
  // Mode cycling wraps both ways.
  CHECK(det::nextCat(det::CAT_ALL, 1) == det::CAT_WIFI);
  CHECK(det::nextCat(det::CAT_META, 1) == det::CAT_ALL);
  CHECK(det::nextCat(det::CAT_ALL, -1) == det::CAT_META);
  det::Cat c = det::CAT_ALL;
  for (int i = 0; i < det::CAT_COUNT; i++) c = det::nextCat(c, 1);
  CHECK(c == det::CAT_ALL);
}

// Proximity beep cadence: silent below -50 dBm, 1000 -> 150 ms linear to -42.
static void testBeep() {
  CHECK(beep_rules::intervalMs(-90) == 0);
  CHECK(beep_rules::intervalMs(-51) == 0);
  CHECK(beep_rules::intervalMs(-50) == 1000);
  CHECK(beep_rules::intervalMs(-46) == 575);
  CHECK(beep_rules::intervalMs(-42) == 150);
  CHECK(beep_rules::intervalMs(-30) == 150);
  for (int d = -50; d < -42; d++) CHECK(beep_rules::intervalMs(d) > beep_rules::intervalMs(d + 1));
  CHECK(beep_rules::kToneHz == 2500 && beep_rules::kToneMs == 30);
}

static void testSignatures() {
  const uint16_t tile = 0xFEED, samsung = 0xFD5A, none = 0x180F, meta = 0xFD5F;
  CHECK(sig::ble(nullptr, 0, &tile, 1, nullptr) & sig::TRK);
  CHECK(sig::ble(nullptr, 0, &samsung, 1, nullptr) & sig::TRK);
  CHECK(sig::ble(nullptr, 0, &none, 1, nullptr) == 0);
  CHECK(sig::ble(nullptr, 0, &meta, 1, nullptr) & sig::META);
  // Apple Find My 0x12: status byte bits 5..4 (0x30) distinguish sender.
  auto makeSep = [](uint8_t status, uint8_t out[29]) {
    memset(out, 0xAA, 29);
    out[0] = 0x4C; out[1] = 0x00; out[2] = 0x12; out[3] = 0x19; out[4] = status;
  };
  uint8_t fmAirTagSep[29], fmAccSep[29], fmPhoneSep[29], fmPodsSep[29];
  makeSep(0x10, fmAirTagSep);  // AirTag separated
  makeSep(0xE0, fmAccSep);     // Find My 3rd-party / AirTag 2 (battery=3, type=0x20)
  makeSep(0x00, fmPhoneSep);   // iPhone / iPad / Mac
  makeSep(0xF0, fmPodsSep);    // AirPods (battery=3, type=0x30)
  const uint8_t fmAirTagNear[] = {0x4C, 0x00, 0x12, 0x02, 0x10, 0x05};
  const uint8_t fmAccNear[] = {0x4C, 0x00, 0x12, 0x02, 0x60, 0x01};
  const uint8_t fmPhoneNear[] = {0x4C, 0x00, 0x12, 0x02, 0x00, 0x01};
  const uint8_t fmPodsNear[] = {0x4C, 0x00, 0x12, 0x02, 0x30, 0x01};
  const uint8_t nearby[] = {0x4C, 0x00, 0x10, 0x05, 0x10, 0x00};
  const uint8_t fmTrunc4[] = {0x4C, 0x00, 0x12, 0x19};
  const uint8_t fmTrunc5[] = {0x4C, 0x00, 0x12, 0x19, 0x10};
  const uint8_t fmTruncNear[] = {0x4C, 0x00, 0x12, 0x02, 0x10};
  const uint8_t fmUnknownLen[] = {0x4C, 0x00, 0x12, 0x04, 0x10, 0x01, 0x02, 0x03};
  const uint8_t fmUnknownTrunc[] = {0x4C, 0x00, 0x12, 0x04, 0x10, 0x01};
  CHECK(sig::ble(fmAirTagSep, sizeof fmAirTagSep, nullptr, 0, nullptr) == sig::TRK);
  CHECK(sig::ble(fmAccSep, sizeof fmAccSep, nullptr, 0, nullptr) == sig::TRK);
  CHECK(sig::ble(fmAirTagNear, sizeof fmAirTagNear, nullptr, 0, nullptr) == sig::TRK);
  CHECK(sig::ble(fmAccNear, sizeof fmAccNear, nullptr, 0, nullptr) == sig::TRK);
  // Full 0x19 frame with type 0x00: iPhone/iPad/Mac or an OpenHaystack-style
  // clone (status byte 0x00) -> kept as TRK | LOW_CONF, silent.
  const uint8_t phoneSepB = sig::ble(fmPhoneSep, sizeof fmPhoneSep, nullptr, 0, nullptr);
  CHECK(phoneSepB == (sig::TRK | sig::LOW_CONF));
  uint8_t cloneSep[29];
  makeSep(0x00, cloneSep);  // OpenHaystack template: 1E FF 4C 00 12 19 00 ...
  CHECK(sig::findMy(cloneSep, sizeof cloneSep) == (sig::TRK | sig::LOW_CONF));
  CHECK(sig::findMy(cloneSep, 28) == 0);  // truncated separated frame
  CHECK(!banner::isEligible(det::BLE, phoneSepB, sig::MAKER_NONE));
  det::Entry amb{};
  amb.kind = det::BLE;
  amb.badges = phoneSepB;
  CHECK(!det::beepFollows(amb, false) && det::beepFollows(amb, true));
  // Battery bits do not change the type bits: 0xC0 still has type 0x00.
  uint8_t battSep[29];
  makeSep(0xC0, battSep);
  CHECK(sig::findMy(battSep, sizeof battSep) == (sig::TRK | sig::LOW_CONF));
  CHECK(sig::ble(fmPhoneNear, sizeof fmPhoneNear, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(fmPodsSep, sizeof fmPodsSep, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(fmPodsNear, sizeof fmPodsNear, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(nearby, sizeof nearby, nullptr, 0, nullptr) == 0);
  // Truncated Find My frames must never match or read out of bounds.
  CHECK(sig::ble(fmTrunc4, sizeof fmTrunc4, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(fmTrunc5, sizeof fmTrunc5, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(fmAirTagSep, 28, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(fmTruncNear, sizeof fmTruncNear, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(fmUnknownTrunc, sizeof fmUnknownTrunc, nullptr, 0, nullptr) == 0);
  // Unknown intact Find My sub-length with tracker bits -> low confidence (silent).
  const uint8_t fmUnk = sig::ble(fmUnknownLen, sizeof fmUnknownLen, nullptr, 0, nullptr);
  CHECK((fmUnk & sig::TRK) && (fmUnk & sig::LOW_CONF));
  const uint8_t metaMfg[] = {0xAB, 0x01, 0x00};
  CHECK(sig::ble(metaMfg, sizeof metaMfg, nullptr, 0, nullptr) & sig::META);
  const uint8_t flockMfg[] = {0xC8, 0x09, 0x00};
  const uint8_t flockBle = sig::ble(flockMfg, sizeof flockMfg, nullptr, 0, nullptr);
  CHECK((flockBle & sig::FLOCK) && (flockBle & sig::LOW_CONF));
  const uint8_t penguin = sig::ble(nullptr, 0, nullptr, 0, "Penguin-1234");
  CHECK((penguin & sig::FLOCK) && (penguin & sig::LOW_CONF));
  CHECK(sig::ble(nullptr, 0, nullptr, 0, "Pixel 8") == 0);
  const uint16_t fdae = 0xFDAE, feaa = 0xFEAA;
  const uint8_t lowTrk = sig::ble(nullptr, 0, &fdae, 1, nullptr);
  CHECK((lowTrk & sig::TRK) && (lowTrk & sig::LOW_CONF));
  CHECK((sig::ble(nullptr, 0, &samsung, 1, nullptr) & sig::LOW_CONF) == 0);
  CHECK(sig::ble(nullptr, 0, &feaa, 1, nullptr) == 0);  // Eddystone, not a tracker
  const uint8_t flockOui[6] = {0xB4, 0x1E, 0x52, 1, 2, 3}, other[6] = {0x3C, 0x22, 0xFB, 1, 2, 3};
  const uint8_t oui = sig::wifi(flockOui, nullptr, 0);
  CHECK((oui & sig::FLOCK) && (oui & sig::LOW_CONF) == 0);
  CHECK(sig::wifi(other, nullptr, 0) == 0);
  const char *ss = "Flock-A1B2C3";
  CHECK(sig::wifi(other, (const uint8_t *)ss, (int)strlen(ss)) & sig::FLOCK);
  const char *home = "HomeNet";
  CHECK(sig::wifi(other, (const uint8_t *)home, (int)strlen(home)) == 0);
  auto skim = [](const char *name) { return sig::ble(nullptr, 0, nullptr, 0, name); };
  const uint8_t hc05 = skim("HC-05");
  CHECK((hc05 & sig::SKIM) && (hc05 & sig::LOW_CONF) && (hc05 & sig::TRK) == 0);
  CHECK(skim("HC-06") == 0);   // factory advertisement is "linvor", not this string
  CHECK(skim("HC-03") == 0);   // no public source puts this string on the air
  CHECK(skim("linvor") & sig::SKIM);
  CHECK(skim("LINVOR") & sig::SKIM);
  CHECK(skim("RN42") & sig::SKIM);
  CHECK(skim("RN42-A1B2") & sig::SKIM);
  CHECK(skim("BT04-A") & sig::SKIM);
  CHECK(skim("RN420") == 0);
  CHECK(skim("x-linvor") == 0);
  CHECK(skim("linvorx") == 0);
  CHECK(skim("prefix RN42") == 0);
  const uint16_t spp = 0x1101;
  const uint8_t sppB = sig::ble(nullptr, 0, &spp, 1, nullptr);
  CHECK((sppB & sig::SKIM) && (sppB & sig::LOW_CONF));
  det::Entry low{};
  low.kind = det::BLE;
  low.badges = sig::TRK | sig::LOW_CONF;
  CHECK(!det::beepFollows(low, false) && det::beepFollows(low, true));
  low.badges = sig::FLOCK | sig::LOW_CONF;
  CHECK(!det::beepFollows(low, false) && det::beepFollows(low, true));
  low.badges = sig::SKIM | sig::LOW_CONF;
  CHECK(!det::beepFollows(low, false) && !det::beepFollows(low, true));
  low.badges = sig::TRK;
  CHECK(det::beepFollows(low, false));
  const uint8_t rnd = sig::RANDOM_ADDR;
  CHECK(det::rotatingGroupId(det::BLE, false, rnd) == det::rotatingGroupId(det::BLE, false, rnd));
  CHECK(det::rotatingGroupBearing(det::BLE, false, rnd) == det::rotatingGroupBearing(det::BLE, false, rnd));
  CHECK(det::rotatingGroupId(det::BLE, false, rnd) != det::rotatingGroupId(det::BLE, false, rnd | sig::TRK));
  CHECK(det::rotatingGroupId(det::WIFI, true, rnd) != det::rotatingGroupId(det::WIFI, false, rnd));
  CHECK(det::rotatingGroupBearing(det::WIFI, false, rnd) < 360);
}


static void testNewMakers() {
  uint8_t mk = 0;
  // Verkada: IEEE MA-L E0:A7:00 + BT SIG UUIDs 0xFD3A, 0xFD3B, 0xFC2C.
  const uint8_t verkMac[6] = {0xE0, 0xA7, 0x00, 0x11, 0x22, 0x33};
  const uint8_t verkNeigh[6] = {0xE0, 0xA7, 0x01, 0x11, 0x22, 0x33};
  const uint8_t verkLocal[6] = {0xE2, 0xA7, 0x00, 0x11, 0x22, 0x33};  // locally administered bit set
  CHECK(sig::wifi(verkMac, nullptr, 0, &mk) == sig::WATCH && mk == sig::MAKER_VERKADA);
  CHECK(sig::wifi(verkNeigh, nullptr, 0, &mk) == 0 && mk == sig::MAKER_NONE);
  CHECK(sig::wifi(verkLocal, nullptr, 0, &mk) == 0);
  CHECK(sig::ble(nullptr, 0, nullptr, 0, nullptr, verkMac, false, &mk) == sig::WATCH && mk == sig::MAKER_VERKADA);
  CHECK(sig::ble(nullptr, 0, nullptr, 0, nullptr, verkMac, true, &mk) == 0);  // random BLE addr: ignore OUI
  const uint16_t vUuids[3] = {0xFD3A, 0xFD3B, 0xFC2C};
  for (uint16_t u : vUuids) {
    CHECK(sig::ble(nullptr, 0, &u, 1, nullptr, nullptr, false, &mk) == sig::WATCH && mk == sig::MAKER_VERKADA);
  }
  const uint16_t vNeigh = 0xFD39;
  CHECK(sig::ble(nullptr, 0, &vNeigh, 1, nullptr) == 0);

  // Redflex: IEEE MA-L 00:30:7E.
  const uint8_t redMac[6] = {0x00, 0x30, 0x7E, 0xAA, 0xBB, 0xCC};
  const uint8_t redNeigh[6] = {0x00, 0x30, 0x7F, 0xAA, 0xBB, 0xCC};
  const uint8_t redLocal[6] = {0x02, 0x30, 0x7E, 0xAA, 0xBB, 0xCC};
  CHECK(sig::wifi(redMac, nullptr, 0, &mk) == sig::WATCH && mk == sig::MAKER_REDFLEX);
  CHECK(sig::wifi(redNeigh, nullptr, 0, &mk) == 0);
  CHECK(sig::wifi(redLocal, nullptr, 0, &mk) == 0);

  // Snap Spectacles: BT SIG company 0x03C2, UUID 0xFE45, IEEE MA-L 98:A4:0E.
  const uint8_t snapMfg[] = {0xC2, 0x03, 0x01};
  const uint8_t snapNeighMfg[] = {0xC3, 0x03, 0x01};
  const uint16_t snapUuid = 0xFE45;
  const uint8_t snapMac[6] = {0x98, 0xA4, 0x0E, 1, 2, 3};
  const uint8_t snapNeigh[6] = {0x98, 0xA4, 0x0F, 1, 2, 3};
  CHECK(sig::ble(snapMfg, sizeof snapMfg, nullptr, 0, nullptr, nullptr, false, &mk) == sig::META && mk == sig::MAKER_SNAP);
  CHECK(sig::ble(snapNeighMfg, sizeof snapNeighMfg, nullptr, 0, nullptr) == 0);
  CHECK(sig::ble(nullptr, 0, &snapUuid, 1, nullptr, nullptr, false, &mk) == sig::META && mk == sig::MAKER_SNAP);
  CHECK(sig::wifi(snapMac, nullptr, 0, &mk) == sig::META && mk == sig::MAKER_SNAP);
  CHECK(sig::wifi(snapNeigh, nullptr, 0, &mk) == 0);
  CHECK(sig::ble(nullptr, 0, nullptr, 0, nullptr, snapMac, true, &mk) == 0);

  // Teal Drones: IEEE MA-L B0:30:C8 (stays WIFI/BLE, never Remote ID / DRONE).
  const uint8_t tealMac[6] = {0xB0, 0x30, 0xC8, 4, 5, 6};
  const uint8_t tealNeigh[6] = {0xB0, 0x30, 0xC9, 4, 5, 6};
  CHECK(sig::wifi(tealMac, nullptr, 0, &mk) == sig::WATCH && mk == sig::MAKER_TEAL);
  CHECK(sig::wifi(tealNeigh, nullptr, 0, &mk) == 0);
  det::Entry tealE{};
  tealE.kind = det::WIFI;
  tealE.badges = sig::WATCH;
  tealE.maker = sig::MAKER_TEAL;
  CHECK(!det::inCat(tealE, det::CAT_RID) && det::isTagged(tealE) && det::isNotable(tealE));

  // PLAUD: BT SIG company 0x0FB2, IEEE MA-L 9C:06:CF -> always LOW_CONF, silent, no banner.
  const uint8_t plaudMfg[] = {0xB2, 0x0F, 0x00};
  const uint8_t plaudMac[6] = {0x9C, 0x06, 0xCF, 7, 8, 9};
  const uint8_t plaudNeigh[6] = {0x9C, 0x06, 0xCE, 7, 8, 9};
  const uint8_t pb = sig::ble(plaudMfg, sizeof plaudMfg, nullptr, 0, nullptr, nullptr, false, &mk);
  CHECK((pb & sig::WATCH) && (pb & sig::LOW_CONF) && mk == sig::MAKER_PLAUD);
  const uint8_t pw = sig::wifi(plaudMac, nullptr, 0, &mk);
  CHECK((pw & sig::WATCH) && (pw & sig::LOW_CONF) && mk == sig::MAKER_PLAUD);
  CHECK(sig::wifi(plaudNeigh, nullptr, 0, &mk) == 0);
  det::Entry plaudE{};
  plaudE.kind = det::BLE;
  plaudE.badges = pb;
  plaudE.maker = sig::MAKER_PLAUD;
  CHECK(!det::beepFollows(plaudE, false) && !det::beepFollows(plaudE, true));
  CHECK(!det::isNotable(plaudE));
  CHECK(!banner::isEligible(plaudE));
  static_assert(sizeof(det::Entry) <= 28, "det::Entry must not grow");
}

static bool gVisFlag = true;
static bool testVisCb(uint32_t, uint32_t) { return gVisFlag; }

static void testPriorityBanner() {
  // Eligibility checks.
  CHECK(banner::isEligible(det::DRONE, 0, sig::MAKER_NONE));
  CHECK(banner::isEligible(det::BLE, sig::TRK, sig::MAKER_NONE));
  CHECK(banner::isEligible(det::WIFI, sig::WATCH, sig::MAKER_VERKADA));
  CHECK(banner::isEligible(det::WIFI, sig::WATCH, sig::MAKER_TEAL));
  CHECK(!banner::isEligible(det::BLE, sig::TRK | sig::LOW_CONF, sig::MAKER_NONE));
  CHECK(!banner::isEligible(det::BLE, sig::SKIM | sig::LOW_CONF, sig::MAKER_NONE));
  CHECK(!banner::isEligible(det::BLE, sig::WATCH | sig::LOW_CONF, sig::MAKER_PLAUD));
  CHECK(!banner::isEligible(det::WIFI, sig::WATCH, sig::MAKER_PLAUD));  // double guard

  // Text formatting: <= 30 chars and no forbidden wording.
  auto checkClean = [](const banner::View &v) {
    CHECK(strlen(v.title) <= 30 && strlen(v.advice) <= 30);
    const char *bad[] = {"camera detected", "filming", "recording", "spying", "you are being tracked", "new tracker", "BASSE", "HAUTE"};
    for (const char *w : bad) {
      CHECK(strstr(v.title, w) == nullptr && strstr(v.advice, w) == nullptr);
    }
  };
  banner::View v{};
  banner::formatSingle(banner::Event{1, 0, det::DRONE, 0, sig::MAKER_NONE}, v);
  CHECK(v.style == banner::STYLE_DRONE && strcmp(v.title, "Drone Remote ID received") == 0);
  checkClean(v);
  banner::formatSingle(banner::Event{2, 0, det::BLE, sig::TRK, sig::MAKER_NONE}, v);
  CHECK(v.style == banner::STYLE_NORMAL && strcmp(v.title, "Item tracker nearby") == 0);
  checkClean(v);
  for (uint8_t m = sig::MAKER_FLOCK; m <= sig::MAKER_TEAL; m++) {
    banner::formatSingle(banner::Event{3, 0, det::WIFI, sig::WATCH, m}, v);
    CHECK(v.style == banner::STYLE_NORMAL && strcmp(v.advice, "Maker ID only. Look around.") == 0);
    checkClean(v);
  }
  banner::formatSummary(5, false, v);
  CHECK(strcmp(v.title, "5 new signals nearby") == 0 && strcmp(v.advice, "Review them in DASH > LOG.") == 0);
  checkClean(v);
  banner::formatSummary(3, true, v);
  CHECK(strcmp(v.title, "3 new signals nearby") == 0 && strcmp(v.advice, "Review them on DASH.") == 0);
  checkClean(v);

  // Boot grace (15 s): multiple arrivals group into one summary at t = 15000.
  banner::Queue q;
  q.reset(0, false);
  for (int i = 0; i < 100; i++) q.push(banner::Event{0x1111, 5000, det::WIFI, sig::WATCH, sig::MAKER_VERKADA});
  CHECK(q.pendingCount() == 1);  // same device 100x -> 1 pending
  CHECK(!q.tick(14999, false));
  CHECK(!q.visible());
  CHECK(q.tick(15000, false));
  CHECK(q.visible() && strcmp(q.view().title, "Verkada signal nearby") == 0);

  // 400 ms touch guard: dismiss ignored at +399 ms, accepted at +400 ms.
  CHECK(!q.canDismiss(15399) && !q.dismiss(15399));
  CHECK(q.visible());
  CHECK(q.canDismiss(15400) && q.dismiss(15400));
  CHECK(!q.visible());

  // 5 devices arrive during a banner -> 1 summary after 10 s cooldown.
  q.push(banner::Event{0x2001, 26000, det::WIFI, sig::WATCH, sig::MAKER_REDFLEX});
  CHECK(q.tick(26000, false));
  CHECK(q.visible() && strcmp(q.view().title, "Redflex signal nearby") == 0);
  for (uint32_t i = 0; i < 5; i++) q.push(banner::Event{0x3000 + i, 27000, det::WIFI, sig::WATCH, sig::MAKER_TEAL});
  // Auto-close at 26000 + 6000 = 32000.
  CHECK(!q.tick(31999, false));
  CHECK(q.tick(32000, false));
  CHECK(!q.visible());
  // Cooldown 10 s: nothing before 42000.
  CHECK(!q.tick(41999, false));
  CHECK(q.tick(42000, false));
  CHECK(q.visible() && strcmp(q.view().title, "5 new signals nearby") == 0);

  // Suppressed during OTA / PRESENCE: hides active banner and waits.
  CHECK(q.tick(43000, true));
  CHECK(!q.visible());
  q.push(banner::Event{0x4001, 44000, det::DRONE, 0, sig::MAKER_NONE});
  CHECK(!q.tick(55000, true));  // still suppressed
  gVisFlag = false;             // device disappeared before OTA ended
  CHECK(!q.tick(56000, false, testVisCb));
  CHECK(!q.visible() && q.pendingCount() == 0);
  gVisFlag = true;
  q.push(banner::Event{0x4002, 57000, det::DRONE, 0, sig::MAKER_NONE});
  CHECK(q.tick(58000, false, testVisCb));
  CHECK(q.visible() && q.view().style == banner::STYLE_DRONE);
}

static void testBannerOverflowAndSkim() {
  banner::Queue q;
  q.reset(0, false);
  for (uint32_t i = 1; i <= 20; i++) {
    const bool stored = q.push(banner::Event{i, 15000, det::BLE, sig::TRK, sig::MAKER_NONE});
    CHECK(stored == (i <= 16));
  }
  CHECK(q.pendingCount() == 16);
  // A duplicate is still updated when the queue is full.
  CHECK(q.push(banner::Event{1, 15001, det::BLE, sig::TRK, sig::MAKER_NONE}));
  CHECK(q.pendingCount() == 16);
  CHECK(q.tick(15001, false));
  CHECK(strcmp(q.view().title, "16 new signals nearby") == 0);

  // Only the last event remains fresh: one single-device banner, not a summary.
  q.reset(0, false);
  for (uint32_t i = 1; i <= 20; i++)
    q.push(banner::Event{i, i == 20 ? 70000u : 1000u, det::BLE, sig::TRK, sig::MAKER_NONE});
  q.push(banner::Event{16, 70000, det::BLE, sig::TRK, sig::MAKER_NONE});
  CHECK(q.tick(70000, false));
  CHECK(strcmp(q.view().title, "Item tracker nearby") == 0);
  CHECK(q.pendingCount() == 0);

  const uint8_t trkMac[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
  const uint8_t flockMac[6] = {0xB4, 0x1E, 0x52, 0x33, 0x44, 0x55};
  const uint8_t metaMac[6] = {0x98, 0xA4, 0x0E, 0x33, 0x44, 0x55};
  const uint8_t watchMac[6] = {0xE0, 0xA7, 0x00, 0x33, 0x44, 0x55};
  struct Case { const uint8_t *mac; uint16_t uuid; uint8_t badge; };
  const Case cases[] = {
      {trkMac, 0xFD5A, sig::TRK},
      {flockMac, 0, sig::FLOCK},
      {watchMac, 0, sig::WATCH},
      {metaMac, 0, sig::META},
  };
  for (const Case &c : cases) {
    for (int hint = 0; hint < 2; hint++) {
      const uint16_t uuids[2] = {c.uuid, 0x1101};
      // hint 0: advertised serial-module name; hint 1: serial-port UUID.
      uint16_t list[2];
      int n = 0;
      if (c.uuid) list[n++] = uuids[0];
      if (hint == 1) list[n++] = uuids[1];
      uint8_t maker = 0;
      const uint8_t plain = sig::ble(nullptr, 0, &c.uuid, c.uuid ? 1 : 0, nullptr, c.mac);
      CHECK((plain & c.badge) && !(plain & sig::LOW_CONF));
      const uint8_t b = sig::ble(nullptr, 0, list, n, hint == 0 ? "HC-05" : nullptr, c.mac, false, &maker);
      CHECK(b == (uint8_t)(plain | sig::SKIM));
      CHECK(banner::isEligible(det::BLE, b, maker));
      det::Entry e{};
      e.kind = det::BLE;
      e.badges = plain;
      e.maker = maker;
      CHECK(det::beepFollows(e, false));
      e.badges = b;
      // Unchanged sound rule: any device marked SKIM stays silent.
      CHECK(!det::beepFollows(e, false) && !det::beepFollows(e, true));
    }
  }

  const uint16_t spp = 0x1101, low = 0xFDAE;
  const uint8_t alone[2] = {
      sig::ble(nullptr, 0, nullptr, 0, "HC-05"),
      sig::ble(nullptr, 0, &spp, 1, nullptr),
  };
  for (uint8_t b : alone) {
    CHECK(b == (sig::SKIM | sig::LOW_CONF));
    CHECK(!banner::isEligible(det::BLE, b, sig::MAKER_NONE));
    det::Entry e{};
    e.kind = det::BLE;
    e.badges = b;
    CHECK(!det::beepFollows(e, false) && !det::beepFollows(e, true));
  }
  CHECK(!banner::isEligible(det::BLE, sig::SKIM, sig::MAKER_NONE));

  // Weak evidence stays weak, and PLAUD stays without a banner.
  const uint8_t weak = sig::ble(nullptr, 0, &low, 1, "HC-05");
  CHECK(weak == (sig::TRK | sig::SKIM | sig::LOW_CONF));
  CHECK(!banner::isEligible(det::BLE, weak, sig::MAKER_NONE));
  const uint8_t plaud[2] = {0xB2, 0x0F};
  uint8_t maker = 0;
  const uint8_t pb = sig::ble(plaud, sizeof plaud, nullptr, 0, "HC-05", nullptr, false, &maker);
  CHECK(!banner::isEligible(det::BLE, pb, maker));
}

int main() {
  testBearing();
  testRssi();
  testWindowAndCreature();
  testPet();
  testCategories();
  testBeep();
  testSignatures();
  testNewMakers();
  testPriorityBanner();
  testBannerOverflowAndSkim();
  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
