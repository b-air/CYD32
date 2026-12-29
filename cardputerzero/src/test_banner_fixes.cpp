// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// PLAUD combined with reliable evidence, expired banner events and the
// StopWatch A button.
#include <stdio.h>
#include <string.h>
#include <initializer_list>
#include <fstream>
#include <sstream>
#include <string>
#include <Arduino.h>
#include "detections.h"
#include "privacy.h"
#include "priority_banner.h"
#include "signatures.h"
#include "ui.h"

static uint32_t fakeMs = 20000;
extern "C" uint32_t millis(void) { return fakeMs; }

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

template <typename Q>
static auto uiTick(Q &q, bool suppressed, int)
    -> decltype(q.tick(fakeMs, suppressed, det::isVisible, det::deferBanner)) {
  return q.tick(fakeMs, suppressed, det::isVisible, det::deferBanner);
}
template <typename Q>
static bool uiTick(Q &q, bool suppressed, long) {
  return q.tick(fakeMs, suppressed, det::isVisible);
}

static int drain(banner::Queue &q) {
  det::BannerEvt ev[det::kBannerRing];
  const int n = det::pollBanners(ev, det::kBannerRing);
  for (int i = 0; i < n; i++)
    if (!q.push(banner::Event{ev[i].id, ev[i].ms, ev[i].kind, ev[i].badges, ev[i].maker}))
      det::deferBanner(ev[i].id);
  return n;
}

static const uint8_t macA[6] = {0x00, 0x11, 0x22, 0x77, 0x01, 0x01};
static const uint8_t macB[6] = {0x00, 0x11, 0x22, 0x77, 0x01, 0x02};

static void sendAdv(const uint8_t mac[6], bool plaud, uint16_t uuid, bool skim = false) {
  const uint8_t mfg[2] = {0xB2, 0x0F};
  const uint16_t list[1] = {uuid};
  uint8_t maker = 0;
  const uint8_t b = sig::ble(plaud ? mfg : nullptr, plaud ? sizeof mfg : 0,
                             uuid ? list : nullptr, uuid ? 1 : 0,
                             skim ? "HC-05" : nullptr, mac, false, &maker);
  det::report(det::BLE, mac, -50, 0, 0, b, maker);
}

static void testPlaud() {
  const uint16_t reliable[] = {0xFD5A, 0xFD5F, 0xFD3A};  // TRK, META, WATCH
  for (int order = 0; order < 2; order++) {
    for (uint16_t uuid : reliable) {
      for (int pinned = 0; pinned < 2; pinned++) {
        det::begin();
        banner::Queue q;
        q.reset(fakeMs - banner::kBootGraceMs, true);
        if (order == 0) {
          sendAdv(macA, true, 0);
          CHECK(drain(q) == 0);
          sendAdv(macA, false, uuid);
        } else {
          sendAdv(macA, false, uuid);
        }
        det::Entry e[4]{};
        CHECK(det::snapshot(e, 4) == 1);
        CHECK(banner::isEligible(e[0]));
        CHECK(det::beepFollows(e[0], pinned != 0));
        int8_t dbm = 0;
        CHECK(det::beepTarget(det::CAT_ALL, pinned != 0, e[0].id, dbm));
        if (order == 1) sendAdv(macA, true, 0);
        CHECK(det::snapshot(e, 4) == 1);
        CHECK(e[0].maker != sig::MAKER_PLAUD);
        CHECK(banner::isEligible(e[0]));
        CHECK(det::beepFollows(e[0], pinned != 0));
        CHECK(det::beepTarget(det::CAT_ALL, pinned != 0, e[0].id, dbm));
        CHECK(drain(q) == 1);
        CHECK(uiTick(q, false, 0));
        CHECK(q.visible());
        CHECK(strstr(q.view().title, "PLAUD") == nullptr);
      }
    }
  }

  for (int pinned = 0; pinned < 2; pinned++) {
    // PLAUD alone, and PLAUD followed only by weak evidence.
    for (int weak = 0; weak < 2; weak++) {
      det::begin();
      banner::Queue q;
      q.reset(fakeMs - banner::kBootGraceMs, true);
      sendAdv(macA, true, 0);
      sendAdv(macA, true, 0);
      if (weak) sendAdv(macA, false, 0xFDAE);
      det::Entry e[4]{};
      CHECK(det::snapshot(e, 4) == 1);
      CHECK(e[0].maker == sig::MAKER_PLAUD);
      CHECK(!banner::isEligible(e[0]));
      CHECK(!det::beepFollows(e[0], pinned != 0));
      int8_t dbm = 0;
      CHECK(!det::beepTarget(det::CAT_ALL, pinned != 0, e[0].id, dbm));
      CHECK(drain(q) == 0);
    }
    // SKIM still silences a reliable tracker that also had a PLAUD hint.
    for (int order = 0; order < 2; order++) {
      det::begin();
      if (order == 0) {
        sendAdv(macA, true, 0);
        sendAdv(macA, false, 0xFD5A, true);
      } else {
        sendAdv(macA, false, 0xFD5A, true);
        sendAdv(macA, true, 0);
      }
      det::Entry e[4]{};
      CHECK(det::snapshot(e, 4) == 1);
      CHECK(banner::isEligible(e[0]));
      CHECK(!det::beepFollows(e[0], pinned != 0));
    }
    // The shared low-confidence rule for one advertisement is unchanged.
    det::begin();
    sendAdv(macA, true, 0xFD5A);
    det::Entry e[4]{};
    CHECK(det::snapshot(e, 4) == 1);
    CHECK(e[0].badges & sig::LOW_CONF);
    CHECK(!banner::isEligible(e[0]));
  }
}

static void testExpiry() {
  det::begin();
  fakeMs = 20000;
  banner::Queue q;
  q.reset(fakeMs - banner::kBootGraceMs, true);

  det::report(det::BLE, macA, -50, 0, 0, sig::TRK);
  CHECK(drain(q) == 1);
  const uint32_t first = fakeMs;
  fakeMs = first + banner::kVisibleMs + 1;
  CHECK(!uiTick(q, true, 0));

  // Another device is shown; the expired one is dropped.
  det::report(det::BLE, macB, -50, 0, 0, sig::TRK);
  CHECK(drain(q) == 1);
  CHECK(uiTick(q, false, 0));
  CHECK(q.visible() && strcmp(q.view().title, "Item tracker nearby") == 0);

  // The expired device returns only after another sighting, once.
  CHECK(drain(q) == 0);
  det::report(det::BLE, macA, -50, 0, 0, sig::TRK);
  CHECK(drain(q) == 1);
  det::report(det::BLE, macA, -50, 0, 0, sig::TRK);
  CHECK(drain(q) == 0);

  const uint32_t shown = fakeMs;
  fakeMs = shown + banner::kDurationMs;
  CHECK(uiTick(q, false, 0));
  CHECK(!q.visible());
  fakeMs = shown + banner::kDurationMs + banner::kCooldownMs - 1;
  CHECK(!uiTick(q, false, 0));
  CHECK(q.pendingCount() == 1);
  fakeMs++;
  CHECK(uiTick(q, false, 0));
  CHECK(q.visible());

  // Displayed events are not repeated by later sightings.
  for (int i = 0; i < 5; i++) {
    fakeMs += 20000;
    uiTick(q, false, 0);
    det::report(det::BLE, macA, -50, 0, 0, sig::TRK);
    det::report(det::BLE, macB, -50, 0, 0, sig::TRK);
    CHECK(drain(q) == 0);
    uiTick(q, false, 0);
    CHECK(!q.visible() && q.pendingCount() == 0);
  }

  // It can expire repeatedly without showing anything by itself, and the
  // announcement must still wait for the cooldown.
  det::begin();
  fakeMs = 300000;
  q.reset(fakeMs - banner::kBootGraceMs, true);
  for (int i = 0; i < 2; i++) {
    det::report(det::BLE, macA, -50, 0, 0, sig::TRK);
    CHECK(drain(q) == 1);
    fakeMs += banner::kVisibleMs + 1;
    CHECK(!uiTick(q, false, 0));
    CHECK(!q.visible() && q.pendingCount() == 0);
  }

  // Start a cooldown with a different device, queue A, then let it wait.
  det::report(det::BLE, macB, -50, 0, 0, sig::TRK);
  CHECK(drain(q) == 1);
  CHECK(uiTick(q, false, 0));
  CHECK(q.dismiss(fakeMs, true));
  const uint32_t closed = fakeMs;
  det::report(det::BLE, macA, -50, 0, 0, sig::TRK);
  CHECK(drain(q) == 1);
  CHECK(!uiTick(q, false, 0));
  fakeMs = closed + banner::kCooldownMs;
  CHECK(uiTick(q, false, 0));
  CHECK(q.visible());
}

// The actual short-A handler extracted from src/ui_round.cpp.
namespace hw {
static bool clicked = false;
static bool btnAClicked() {
  const bool c = clicked;
  clicked = false;
  return c;
}
}
static banner::Queue *prioQ = nullptr;
static int hidden = 0, navigated = 0;
static void *prioBox = nullptr, *keyAL = nullptr;
static ui::Screen cur = ui::SONAR;
constexpr int LV_OBJ_FLAG_HIDDEN = 1;
static void lv_obj_add_flag(void *, int) { hidden++; }
static void lv_label_set_text(void *, const char *) {}
static void goNext() { navigated++; }
static void pressA(banner::Queue *q) {
  prioQ = q;
  hw::clicked = true;
#include "stopwatch_button.inc"
}

static void testStopWatchButton() {
  banner::Queue q;
  fakeMs = 20000;
  q.reset(fakeMs - banner::kBootGraceMs, false);
  CHECK(q.push(banner::Event{1, fakeMs, det::BLE, sig::TRK, sig::MAKER_NONE}));
  CHECK(q.tick(fakeMs, false));
  CHECK(q.visible());
  const uint32_t shown = fakeMs;

  for (uint32_t dt : {0u, 1u, banner::kTouchGuardMs - 1}) {
    fakeMs = shown + dt;
    pressA(&q);
    CHECK(q.visible());
    CHECK(hidden == 0 && navigated == 0);
  }
  fakeMs = shown + banner::kTouchGuardMs;
  pressA(&q);
  CHECK(!q.visible());
  CHECK(hidden == 1 && navigated == 0);

  pressA(&q);
  CHECK(navigated == 1);
  pressA(nullptr);
  CHECK(navigated == 2);
}

static void checkExpiryWiring(const std::string &root) {
  for (const char *file : {"src/ui.cpp", "src/ui_round.cpp", "cardputerzero/src/app.cpp"}) {
    std::ifstream in(root + "/" + file);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string content = ss.str();
    const bool ok = content.find(", det::isVisible, det::deferBanner)") != std::string::npos;
    if (!ok) fprintf(stderr, "%s: expired banner events are not released\n", file);
    CHECK(ok);
  }
}

int main(int argc, char **argv) {
  privacy::begin();
  const char *which = argc > 1 ? argv[1] : "all";
  if (!strcmp(which, "all") || !strcmp(which, "plaud")) testPlaud();
  if (!strcmp(which, "all") || !strcmp(which, "expiry")) testExpiry();
  if ((!strcmp(which, "all") || !strcmp(which, "expiry")) && argc > 2) checkExpiryWiring(argv[2]);
  if (!strcmp(which, "all") || !strcmp(which, "button")) testStopWatchButton();
  printf("banner fixes (%s): %d checks, %d failed\n", which, checks, fails);
  return fails ? 1 : 0;
}
