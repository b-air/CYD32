// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Runs the actual CardputerZero UI loop with two different clocks, as on
// fbdev, where LVGL counts from system start and millis() from app start.
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>

static uint32_t appMs = 50000;
static uint32_t lvMs() { return appMs + 120000; }
static int testSleep(useconds_t usec);
extern "C" uint32_t millis(void) { return appMs; }

// Advance the controlled clocks at the end of each iteration of the real loop.
#define usleep testSleep
#include "app.cpp"
#undef usleep

static int fails = 0, step = 0;
static void check(bool ok, const char *what) {
  if (!ok) {
    fails++;
    fprintf(stderr, "FAIL step %d: %s\n", step, what);
  }
}
static bool bannerShown() {
  return czui::prioQ.visible() && czui::prio_box &&
         !lv_obj_has_flag(czui::prio_box, LV_OBJ_FLAG_HIDDEN);
}
static void flush(lv_display_t *d, const lv_area_t *, uint8_t *) { lv_display_flush_ready(d); }

static void reportTracker(uint8_t n) {
  const uint8_t mac[6] = {0x00, 0x11, 0x22, 0x33, 0x44, n};
  det::report(det::BLE, mac, -50, 0, 0, sig::TRK);
}

static int testSleep(useconds_t usec) {
  (void)usec;
  using namespace czui;
  switch (step++) {
    case 0:
      check(!bannerShown(), "no banner during the first 15 s after app start");
      // Remove the initial help overlay without writing any user settings.
      if (help_box) { lv_obj_delete(help_box); help_box = nullptr; }
      appMs = 60000;
      break;
    case 1:
      check(!bannerShown(), "no banner before 15 s after app start");
      appMs = 65100;
      break;
    case 2:
      check(bannerShown(), "simulated signals are shown 15 s after app start");
      cz_esc_hint();
      check(!bannerShown() && esc_box == nullptr, "Esc closes the banner");
      reportTracker(1);
      appMs += 1000;
      break;
    case 3:
      check(!bannerShown(), "cooldown after Esc prevents an immediate banner");
      reportTracker(1);
      appMs += banner::kCooldownMs;
      break;
    case 4:
      check(bannerShown() && strcmp(prioQ.view().title, "Item tracker nearby") == 0,
            "a new tracker is shown after the cooldown");
      appMs += banner::kDurationMs;
      break;
    case 5:
      check(!bannerShown(), "banner closes automatically after its duration");
      quit = true;
      break;
    default:
      quit = true;
  }
  return 0;
}

int main() {
  unsetenv("HOME");
  lv_init();
  lv_tick_set_cb(lvMs);
  static uint8_t buf[320 * 10 * 2];
  lv_display_t *d = lv_display_create(320, 170);
  lv_display_set_buffers(d, buf, nullptr, sizeof buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(d, flush);
  CzOpts o;
  o.sim = true;
  o.frames = 10;
  cz_app(o);
  check(step >= 6, "all scenario steps ran");
  printf("banner UI test: %d failed\n", fails);
  return fails ? 1 : 0;
}
