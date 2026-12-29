// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Native 466x466 round HUD for the M5Stack StopWatch (v9 phosphor design,
// full-panel layout). Compiled
// only for that target; the CYD rectangular UI stays in src/ui.cpp.
#ifdef CYD32_HW_M5STACK_STOPWATCH
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <esp_heap_caps.h>
#include "lvgl.h"
#include "cyd32_build_gen.h"
#include "creature.h"
#include "detections.h"
#include "hw.h"
#include "ota_portal.h"
#include "ota_wifi.h"
#include "presence.h"
#include "privacy.h"
#include "scanner.h"
#include "ui_layout.h"
#include "wardriving.h"
#include "cyd32_sonar_theme.h"
#include "creature_rules.h"
#include "rssi_track.h"
#include "signatures.h"
#include "priority_banner.h"
#include <new>
#include "ui_common.h"
#include "ui_radar.h"
#include "ui_feed.h"
#include "beep.h"
#include "big_alloc.h"
#include "src/core/lv_obj_event_private.h"  // lv_hit_test_info_t (polar tab hit test)

// Boot logo tile: "M5Stack" glitch logo, I4, StopWatch background baked in.
#define CYD32_SW_BOOT_LOGO img_m5stack_logo_sw

namespace {
// StopWatch: green phosphor on every screen (user request, 18 Nov 2026). The
// former Y3-d tokens map to the v9 greens; yellow #FCEE0A is for drones only;
// red stays for warnings (unsigned mode, downgrade, failures).
constexpr uint16_t COL_BG = CYD32_SONAR_BG_SW, COL_YEL = CYD32_SONAR_G4, COL_CYAN = CYD32_SONAR_G5;
constexpr uint16_t COL_WHITE = 0xFFFF;  // #F8FCF8, the CREA title and stats
constexpr uint16_t COL_HIT = 0xF80E, COL_OK = CYD32_SONAR_G4, COL_TEXT = CYD32_SONAR_G5;
constexpr uint16_t COL_DRONE = CYD32_SONAR_DRONE;
constexpr uint16_t COL_DIM = CYD32_SONAR_G2, COL_GRID = CYD32_SONAR_G1, COL_MISS = CYD32_SONAR_G3;
constexpr uint16_t COL_TRACK = CYD32_SONAR_G1, COL_RIM = CYD32_SONAR_G3;
constexpr int CX = CYD32_CX, CY = CYD32_CY;
constexpr int kTitleY = 32;  // screen title (Montserrat 16), status line below at y = 58
constexpr float PI = 3.14159265f;

lv_color_t C(uint16_t v) {
  return lv_color_make(((v >> 11) & 0x1f) << 3, ((v >> 5) & 0x3f) << 2, (v & 0x1f) << 3);
}

lv_obj_t *scr, *content, *tabbar, *banner, *statusBand, *statusBat;
lv_obj_t *bootMsg[3];
ui::Screen cur = ui::BOOT;
// Back history for a long KEYA press (8 screens, RAM only).
ui::Screen backStk[8];
int backN = 0;
bool navBack = false;
bool updateReq = false, cancelReq = false;
int menuSel = 0;
uint32_t nowMs = 0;
lv_timer_t *btnTimer = nullptr, *sonarTimer = nullptr;
// Chrome: one custom-drawn frame (yellow rim, dim rings, compass ticks) for the
// Y3-d screens, hidden on the phosphor screens (boot, sonar, wardriving) that
// draw their own scope. One object instead of 5 rings + 36 line objects.
lv_obj_t *frame, *keyA, *keyAL, *keyB, *keyBL;
lv_obj_t *prioBox = nullptr, *prioTitle = nullptr, *prioAdvice = nullptr;
banner::Queue *prioQ = nullptr;
bool phosphor = false;
// Phosphor screens
lv_obj_t *radarObj, *bootLogo, *bootTitle, *scanLine, *bootLoad;
lv_timer_t *fxTimer = nullptr;
uint32_t fxNext = 0, fxEnd = 0;
int16_t scanY = 0;
lv_obj_t *hudW, *hudB, *hudR, *hudSel, *hudSel2, *hudMode, *hudBeep;
lv_obj_t *wdCnt[3], *wdRid;
uint32_t trackedId = 0;
bool hasTracked = false;

det::Entry selEnt{};
bool haveSel = false;

lv_obj_t *detBody, *histBar[16];
int8_t hist[16];
int histN = 0;
uint32_t histLast = 0;

lv_obj_t *otaToken, *otaInfo, *otaMsg, *otaPct, *otaConfirm, *otaClose, *otaSeg[17];
lv_obj_t *wdTimerLbl, *wdRecLbl, *wdRecDot;
lv_obj_t *cntArc[3], *cntNum[3], *cntBadge, *cntSub;
// Dashboard (COUNTERS): page 0 = counters, 1..5 = uic::View lists.
int dashPage = 0, rowSel = 0;
constexpr int kRows = 7;
lv_obj_t *pageTitle, *rowLbl[kRows], *rowBox, *emptyLbl;
det::Entry rowEnt[kRows];
// One snapshot scratch for every view (all on the LVGL task; no caller reads
// it after calling another view function). These view buffers are allocated
// once in ui::begin() in PSRAM (cyd32_big_alloc): v0.2.0-test5 kept ~8 KB of
// them in internal .bss.
det::Entry *gSnap = nullptr;
int rowN = 0;
constexpr int kSonarMax = 24;
det::Entry *sonarEnt = nullptr;
radar::Contact *sonarRc = nullptr, *wardRc = nullptr;
int sonarN = 0, sonarSel = -1;

// Creature renderer: decode I4 into 64x64 RGB565A8, then integer x3
// nearest-neighbour into a shared PSRAM buffer (192x192). LVGL 9 cannot
// scale I4 directly.
constexpr int kSpr = 64, kNN = 3, kBig = kSpr * kNN;
constexpr size_t kI4Size = kSpr * kSpr / 2;
constexpr size_t kRgb64 = kSpr * kSpr * 3;
constexpr size_t kRgb192 = kBig * kBig * 3;
uint8_t *pool = nullptr, *i4Buf = nullptr, *i4Draw = nullptr, *rgb64 = nullptr, *rgb192 = nullptr;
lv_image_dsc_t rgbDsc;
const cyd32_creature_t *curSpec = nullptr;
const cyd32_anim_t *anim = nullptr;
lv_timer_t *animTimer = nullptr;
lv_obj_t *creaImg, *creaInfo, *flash;
uint16_t animFrame = 0;
bool playingHappy = false, reactReq = false, playingHatch = false;
uint32_t lastUniques = 0, growStart = 0, popStart = 0;
uint16_t growFrom = 256, growTo = 256;
uint8_t popping = 0;
constexpr uint32_t kGrowMs = 560, kPopMs = 560;
// V4: the egg (first hatch frame) sits for 3 s before the hatch plays; the
// baby then grows with unique detections (creature::size()).
constexpr uint32_t kEggIdleMs = 3000;
uint32_t eggHoldUntil = 0;
// Egg: the first hatch frame, held until the first detection (creature_rules.h).
bool eggWait = false;
constexpr int kCreaPY = 288;      // creature pivot (bottom centre) y; was 296
constexpr int kCreaInfoY = 292;   // two white stat lines, just under the pivot
constexpr int kCreaBtnX = 12, kCreaBtnY = 222, kCreaBtnW = 84, kCreaBtnH = 52;
constexpr int kCreaOkY = 204;     // "B OK" sits above the focused button
lv_obj_t *petBtn = nullptr, *feedBtn = nullptr, *petLbl = nullptr, *feedLbl = nullptr, *okTag = nullptr;
int creaFocus = 0;                // 0 = PET, 1 = FEED
constexpr uint32_t kTickMs = 120; // creature timer (3x upscale per compose)
uint32_t lastAdv = 0, petUntil = 0;
int petForgot = 0;

lv_obj_t *label(lv_obj_t *p, const char *t, const lv_font_t *f, uint16_t col) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, t);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, C(col), 0);
  return l;
}
lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, uint16_t bg) {
  lv_obj_t *o = lv_obj_create(p);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, C(bg), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}
lv_obj_t *button(lv_obj_t *p, const char *t, int x, int y, int w, int h, lv_event_cb_t cb, void *ud, uint16_t col = COL_YEL) {
  lv_obj_t *b = box(p, x, y, w, h, COL_BG);
  lv_obj_set_style_border_color(b, C(col), 0);
  lv_obj_set_style_border_width(b, 2, 0);
  lv_obj_set_style_radius(b, 6, 0);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(b, C(COL_GRID), LV_STATE_PRESSED);
  lv_obj_t *l = label(b, t, &lv_font_montserrat_18, col);
  lv_obj_center(l);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}
void onShow(lv_event_t *e) { ui::show((ui::Screen)(intptr_t)lv_event_get_user_data(e)); }

lv_obj_t *mkArc(lv_obj_t *p, int x, int y, int s, int a0, int a1, uint16_t bg, uint16_t fg, int w) {
  lv_obj_t *a = lv_arc_create(p);
  lv_obj_set_pos(a, x, y);
  lv_obj_set_size(a, s, s);
  lv_arc_set_bg_angles(a, a0, a1);
  lv_arc_set_range(a, 0, 100);
  lv_arc_set_value(a, 0);
  lv_obj_set_style_arc_width(a, w, LV_PART_MAIN);
  lv_obj_set_style_arc_width(a, w, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(a, C(bg), LV_PART_MAIN);
  lv_obj_set_style_arc_color(a, C(fg), LV_PART_INDICATOR);
  lv_obj_set_style_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
  lv_obj_set_style_width(a, 0, LV_PART_KNOB);
  lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
  return a;
}

// Bezel for the non-sonar screens (README section 7): G2 ring at r = 207,
// 10 deg G2 / 30 deg G3 ticks pointing inward, with a gap behind the tab band.
void drawFrame(lv_event_t *e) {
  lv_layer_t *L = lv_event_get_layer(e);
  const bool band = tabbar && !lv_obj_has_flag(tabbar, LV_OBJ_FLAG_HIDDEN);
  const int gap0 = band ? SW_TAB_BRG0 : 1, gap1 = band ? SW_TAB_BRG1 : 0;
  lv_draw_arc_dsc_t a;
  lv_draw_arc_dsc_init(&a);
  a.center.x = CX; a.center.y = CY;
  a.radius = SW_RIM_R;
  a.width = 1;
  a.color = C(COL_DIM);
  if (band) { a.start_angle = gap1 - 90; a.end_angle = gap0 - 90 + 360; }
  else { a.start_angle = 0; a.end_angle = 360; }
  lv_draw_arc(L, &a);
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.width = 1;
  for (int b = 0; b < 360; b += 10) {
    if (gap0 <= gap1 && b >= gap0 && b <= gap1) continue;
    const bool b30 = b % 30 == 0;
    int16_t x0, y0, x1, y1;
    radar::polar(SW_RIM_R, b, x0, y0);
    radar::polar(SW_RIM_R - (b30 ? 9 : 5), b, x1, y1);
    d.p1.x = CX + x0; d.p1.y = CY + y0; d.p2.x = CX + x1; d.p2.y = CY + y1;
    d.color = C(b30 ? COL_MISS : COL_DIM);
    lv_draw_line(L, &d);
  }
}

// --- A / B key tags ---------------------------------------------------------
// The physical keys sit at about 10 and 2 o'clock: KEYA near bearing 310,
// KEYB near bearing 050 (user measurement, 18 Nov 2026). Short A = NEXT,
// short B = SELECT; long A = BACK, long B = SONAR home (shown on the MENU hub).
// On CREATURE only, the captions read PET/FEED and OK: short A toggles which
// action is focused, short B confirms it. The long presses stay the same.
// One helper places the tags on every screen: a 2 px G4 tick on the bezel
// pointing at the key, the key letter just inside it (between the 300 / 330
// and 030 / 060 bearing labels), and the caption further in.
constexpr int kKeyBrgA = 310, kKeyBrgB = 50;
// (The radar widget's own 090 / 270 key ticks, SW_KEYTAG_TICK_R0/R1, are
// left untouched and disabled: ui_radar.cpp is shared with the CYD.)
constexpr int kKeyTickR0 = 216, kKeyTickR1 = 228, kKeyLetterR = 200;
lv_obj_t *keyTicks;
void drawKeyTicks(lv_event_t *e) {
  lv_layer_t *L = lv_event_get_layer(e);
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.width = 2;
  d.color = C(CYD32_SONAR_G4);
  const int keyBrg[2] = {kKeyBrgA, kKeyBrgB};
  for (int b : keyBrg) {
    int16_t x0, y0, x1, y1;
    radar::polar(kKeyTickR0, b, x0, y0);
    radar::polar(kKeyTickR1, b, x1, y1);
    d.p1.x = CX + x0; d.p1.y = CY + y0; d.p2.x = CX + x1; d.p2.y = CY + y1;
    lv_draw_line(L, &d);
  }
}
void placeAt(lv_obj_t *o, int r, int brg) {
  int16_t dx, dy;
  radar::polar(r, brg, dx, dy);
  lv_obj_align(o, LV_ALIGN_CENTER, dx, dy);
}
// Captions sit just below the letter on the plain screens, and between the
// third range ring and the rim on the scope screens, where the 300 / 060
// bearing labels occupy the space below the letters.
void placeKeyTags(bool scope) {
  placeAt(keyA, kKeyLetterR, kKeyBrgA);
  placeAt(keyB, kKeyLetterR, kKeyBrgB);
  if (scope) {  // inside the rim, 8 deg nearer the top: clear of the 300 / 060 labels
    placeAt(keyAL, 150, kKeyBrgA + 8);
    placeAt(keyBL, 150, kKeyBrgB - 8);
  } else {
    int16_t dx, dy;
    radar::polar(kKeyLetterR, kKeyBrgA, dx, dy);
    lv_obj_align(keyAL, LV_ALIGN_CENTER, dx, dy + 20);
    radar::polar(kKeyLetterR, kKeyBrgB, dx, dy);
    lv_obj_align(keyBL, LV_ALIGN_CENTER, dx, dy + 20);
  }
}

// --- curved tab band -----------------------------------------------------------
constexpr int kBandX = 36, kBandY = 300, kBandW = 394, kBandH = 166;  // bbox of the hit area (drawn band + slack)
const ui::Screen kTabScr[4] = {ui::SONAR, ui::COUNTERS, ui::CREATURE, ui::MENU};
const char *kTabTxt[4] = {"SONAR", "DASH", "CREA", "MENU"};
// Generous polar hit test: 8 px inside the drawn band, anything outside it
// up to the panel edge (the glass bezel), and 6 deg beyond each end. A press
// in a gap between two tabs goes to the nearer one.
constexpr int kBandHitR0 = SW_TAB_R0 - 8, kBandHitSlack = 6;
int bandTabAt(int x, int y) {
  const int dx = x - CX, dy = y - CY;
  const int r2 = dx * dx + dy * dy;
  if (r2 < kBandHitR0 * kBandHitR0) return -1;
  const int brg = radar::bearingOf(dx, dy);
  if (brg < SW_TAB_BRG0 - kBandHitSlack || brg > SW_TAB_BRG1 + kBandHitSlack) return -1;
  const int i = (SW_TAB_BRG1 - brg) / SW_TAB_SPAN_DEG;
  return i < 0 ? 0 : i > 3 ? 3 : i;
}
void onBand(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_HIT_TEST) {
    lv_hit_test_info_t *info = static_cast<lv_hit_test_info_t *>(lv_event_get_param(e));
    info->res = bandTabAt(info->point->x, info->point->y) >= 0;
  } else if (code == LV_EVENT_CLICKED) {
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    const int i = bandTabAt(p.x, p.y);
    if (i >= 0) {
      char t[24];
      snprintf(t, sizeof t, "tab %s", kTabTxt[i]);
      hw::touchHit(t);
      ui::show(kTabScr[i]);
    }
  } else if (code == LV_EVENT_DRAW_MAIN) {
    lv_layer_t *L = lv_event_get_layer(e);
    const int active = cur == ui::SONAR ? 0 : cur == ui::COUNTERS ? 1 : cur == ui::CREATURE ? 2 : cur == ui::MENU ? 3 : -1;
    const uint16_t onFill = CYD32_SONAR_G4, offFill = CYD32_SONAR_G1;
    const uint16_t outline = CYD32_SONAR_G2, offText = CYD32_SONAR_G4;
    for (int i = 0; i < 4; i++) {
      const int hi = SW_TAB_BRG1 - i * SW_TAB_SPAN_DEG - SW_TAB_GAP_DEG / 2;
      const int lo = SW_TAB_BRG1 - (i + 1) * SW_TAB_SPAN_DEG + SW_TAB_GAP_DEG / 2;
      const bool on = i == active;
      lv_draw_arc_dsc_t a;
      lv_draw_arc_dsc_init(&a);
      a.center.x = CX; a.center.y = CY;
      a.start_angle = lo - 90; a.end_angle = hi - 90;  // bearing 0 = up, LVGL 0 = 3 o'clock
      a.radius = SW_TAB_R1;
      a.width = SW_TAB_R1 - SW_TAB_R0;
      a.color = C(on ? onFill : offFill);
      lv_draw_arc(L, &a);
      if (!on) {
        a.width = 1;
        a.color = C(outline);
        lv_draw_arc(L, &a);
        a.radius = SW_TAB_R0 + 1;
        lv_draw_arc(L, &a);
        lv_draw_line_dsc_t d;
        lv_draw_line_dsc_init(&d);
        d.color = C(outline);
        d.width = 1;
        const int edges[2] = {lo, hi};
        for (int b : edges) {
          int16_t x0, y0, x1, y1;
          radar::polar(SW_TAB_R0, b, x0, y0);
          radar::polar(SW_TAB_R1, b, x1, y1);
          d.p1.x = CX + x0; d.p1.y = CY + y0; d.p2.x = CX + x1; d.p2.y = CY + y1;
          lv_draw_line(L, &d);
        }
      }
      int16_t tx, ty;
      radar::polar((SW_TAB_R0 + SW_TAB_R1) / 2, (lo + hi) / 2, tx, ty);
      lv_draw_label_dsc_t ld;
      lv_draw_label_dsc_init(&ld);
      ld.font = &lv_font_montserrat_18;
      ld.color = C(on ? COL_BG : offText);
      ld.text = kTabTxt[i];
      ld.align = LV_TEXT_ALIGN_CENTER;
      const lv_area_t ta = {CX + tx - 36, CY + ty - 10, CX + tx + 36, CY + ty + 10};
      lv_draw_label(L, &ld, &ta);
    }
  }
}

void refreshStatus() {
  if (statusBand) {
    // "W!" in red when the Wi-Fi scanner failed to start (same slot as "2.4G").
    const bool wFail = scanner::wifiFailed();
    lv_label_set_text(statusBand, wFail ? "W!" : scanner::wifiActive() ? "2.4 GHz only" : "BLE");
    lv_obj_set_style_text_color(statusBand, C(wFail ? COL_HIT : CYD32_SONAR_G3), 0);
  }
  if (statusBat) {
    char t[8];
    snprintf(t, sizeof t, "%d%%", hw::batteryPct());
    lv_label_set_text(statusBat, t);
  }
  if (banner) {
    // Red banner for the whole LAN update session (it ends with a reboot).
    if (ota_portal::state().phase != ota_portal::IDLE) lv_obj_remove_flag(banner, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(banner, LV_OBJ_FLAG_HIDDEN);
  }
}

void buildChrome() {
  scr = lv_screen_active();
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, C(COL_BG), 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_radius(scr, LV_RADIUS_CIRCLE, 0);
  // No clip_corner here: on a parent with children, LVGL 9.2 renders them into
  // two ARGB8888 layers as tall as the radius (466 x 233 x 4 = 434 KB each).
  // That cannot fit in LV_MEM_SIZE, the layer allocation fails, and with
  // LV_OS_NONE lv_draw_dispatch_wait_for_request() spins forever: the first
  // frame never reaches the flush callback (black screen in v0.2.0-test2).
  // The round glass already hides the corners, so nothing is lost.

  frame = lv_obj_create(scr);
  lv_obj_remove_style_all(frame);
  lv_obj_set_size(frame, CYD32_SCREEN_W, CYD32_SCREEN_H);
  lv_obj_remove_flag(frame, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(frame, drawFrame, LV_EVENT_DRAW_MAIN, nullptr);

  content = box(scr, 0, 0, CYD32_SCREEN_W, CYD32_SCREEN_H, COL_BG);
  lv_obj_set_style_bg_opa(content, LV_OPA_TRANSP, 0);

  keyA = label(scr, "A", &lv_font_montserrat_16, COL_YEL);
  keyAL = label(scr, "NEXT", &lv_font_montserrat_16, COL_YEL);
  keyB = label(scr, "B", &lv_font_montserrat_16, COL_CYAN);
  keyBL = label(scr, "SELECT", &lv_font_montserrat_16, COL_CYAN);

  keyTicks = lv_obj_create(scr);
  lv_obj_remove_style_all(keyTicks);
  lv_obj_set_size(keyTicks, CYD32_SCREEN_W, CYD32_SCREEN_H);
  lv_obj_remove_flag(keyTicks, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(keyTicks, drawKeyTicks, LV_EVENT_DRAW_MAIN, nullptr);

  statusBand = label(scr, "2.4G", &lv_font_montserrat_16, COL_CYAN);
  statusBat = label(scr, "", &lv_font_montserrat_16, COL_OK);

  banner = box(scr, 120, 52, 226, 16, COL_HIT);
  lv_obj_t *bl = label(banner, "OTA OPEN - UNSIGNED, LAN", &lv_font_montserrat_16, COL_TEXT);
  lv_obj_center(bl);
  lv_obj_add_flag(banner, LV_OBJ_FLAG_HIDDEN);

  // Curved tab band: annulus r 148-206 over bearings 230 -> 130 (bottom),
  // SONAR / DASH / CREA / MENU left to right, polar hit test.
  tabbar = lv_obj_create(scr);
  lv_obj_remove_style_all(tabbar);
  lv_obj_set_pos(tabbar, kBandX, kBandY);
  lv_obj_set_size(tabbar, kBandW, kBandH);
  lv_obj_add_flag(tabbar, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(tabbar, LV_OBJ_FLAG_ADV_HITTEST);
  lv_obj_remove_flag(tabbar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(tabbar, onBand, LV_EVENT_ALL, nullptr);

  // Priority banner: created once outside content, hidden by default.
  // No radius/clip_corner/alpha/shadow so LVGL never allocates an offscreen layer.
  prioBox = box(scr, 83, 124, 300, 72, CYD32_SONAR_G1);
  lv_obj_set_style_border_width(prioBox, 1, 0);
  lv_obj_set_style_border_color(prioBox, C(CYD32_SONAR_G4), 0);
  lv_obj_add_flag(prioBox, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(prioBox, LV_OBJ_FLAG_EVENT_BUBBLE);
  prioTitle = label(prioBox, "", &lv_font_montserrat_18, COL_WHITE);
  lv_obj_set_pos(prioTitle, 10, 12);
  lv_obj_set_width(prioTitle, 280);
  lv_label_set_long_mode(prioTitle, LV_LABEL_LONG_CLIP);
  prioAdvice = label(prioBox, "", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_set_pos(prioAdvice, 10, 42);
  lv_obj_set_width(prioAdvice, 280);
  lv_label_set_long_mode(prioAdvice, LV_LABEL_LONG_CLIP);
  lv_obj_add_flag(prioBox, LV_OBJ_FLAG_HIDDEN);
}

void raiseOtaBanner() { if (banner && !lv_obj_has_flag(banner, LV_OBJ_FLAG_HIDDEN)) lv_obj_move_foreground(banner); }
void setTabs(bool on) {
  if (on) lv_obj_remove_flag(tabbar, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(tabbar, LV_OBJ_FLAG_HIDDEN);
}

// Per-screen chrome theme: phosphor key tags and centred status line on the
// sonar-theme screens, Y3-d elsewhere.
void styleChrome() {
  if (phosphor) lv_obj_add_flag(frame, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_remove_flag(frame, LV_OBJ_FLAG_HIDDEN);
  const bool keys = cur != ui::BOOT && cur != ui::OTA;  // KEYA does nothing while an update runs
  lv_obj_t *const keyObjs[4] = {keyA, keyAL, keyB, keyBL};
  for (lv_obj_t *o : keyObjs) {
    if (keys) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
  // Key tags as on the sonar screen, on every screen: A / B in unscii_16 G4
  // next to the 2 px rim tick at 270 / 090 deg, captions in Montserrat 12 G3.
  lv_obj_set_style_text_font(keyA, &lv_font_unscii_16, 0);
  lv_obj_set_style_text_font(keyB, &lv_font_unscii_16, 0);
  lv_obj_set_style_text_font(keyAL, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_font(keyBL, &lv_font_montserrat_16, 0);
  if (keys) lv_obj_remove_flag(keyTicks, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(keyTicks, LV_OBJ_FLAG_HIDDEN);
  placeKeyTags(phosphor);
  lv_label_set_text(keyAL, (prioQ && prioQ->visible()) ? "CLOSE" : (cur == ui::CREATURE ? "PET/FEED" : "NEXT"));
  lv_label_set_text(keyBL, cur == ui::CREATURE ? "OK" : "SELECT");
  lv_obj_set_style_text_color(keyA, C(CYD32_SONAR_G4), 0);
  lv_obj_set_style_text_color(keyAL, C(CYD32_SONAR_G3), 0);
  lv_obj_set_style_text_color(keyB, C(CYD32_SONAR_G4), 0);
  lv_obj_set_style_text_color(keyBL, C(CYD32_SONAR_G3), 0);
  if (cur == ui::BOOT) {
    lv_obj_add_flag(statusBand, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(statusBat, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_remove_flag(statusBand, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(statusBat, LV_OBJ_FLAG_HIDDEN);
  }
  // Status ("2.4 GHz only" and the battery) under the title on every screen.
  const int sy = phosphor ? 98 : 58;
  lv_obj_align(statusBand, LV_ALIGN_TOP_MID, -36, sy);
  lv_obj_align(statusBat, LV_ALIGN_TOP_MID, 108, sy);
  lv_obj_set_style_text_color(statusBat, C(CYD32_SONAR_G3), 0);
  lv_obj_invalidate(frame);
  lv_obj_invalidate(tabbar);
}

uint32_t mix(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; return x; }

void goBack();
void goHome();
void goNext();
void doSelect();
void stepSonarMode(int step);

// KEYA / KEYB (user spec, 22 Nov 2026): short A = next item, short B =
// select / open detail, long A (>= 500 ms) = back, long B = SONAR home.
// A + B held together = MENU (unchanged).
void btnTick(lv_timer_t *) {
  if (cur == ui::BOOT) { hw::clearButtons(); return; }  // no key actions during the splash
  const bool aHold = hw::btnAHeld(), bHold = hw::btnBHeld();
  if (aHold || bHold) {
    if ((aHold && (bHold || hw::btnBPressed())) || (bHold && hw::btnAPressed())) {
      hw::clearButtons();
      if (cur != ui::OTA) ui::show(ui::MENU);
      return;
    }
    // Mode changes are a touch arc on the scope. Short A / B never change it,
    // and a long press is back / home here too.
    if (aHold) goBack();
    else goHome();
    return;
  }
  if (hw::btnAClicked()) {
    if (prioQ && prioQ->visible()) {
      // While a banner is visible, A belongs to it. During the guard time the
      // press is absorbed instead of changing the screen.
      if (prioQ->dismiss(millis())) { lv_obj_add_flag(prioBox, LV_OBJ_FLAG_HIDDEN); lv_label_set_text(keyAL, cur == ui::CREATURE ? "PET/FEED" : "NEXT"); }
    } else goNext();
  }
  if (hw::btnBClicked()) doSelect();
}

// --- phosphor helpers -------------------------------------------------------
radar::Style swStyle(ui::Screen sc) {
  radar::Style s{};
  s.cx = CX; s.cy = CY;
  s.bg = CYD32_SONAR_BG_SW;
  s.wedge = cyd32_sonar_wedge_sw;
  s.droneRamp = cyd32_sonar_drone_decay_sw;
  s.tick5 = SW_TICK_LEN_5; s.tick10 = SW_TICK_LEN_10; s.tick30 = SW_TICK_LEN_30;
  s.skip0 = 1; s.skip1 = 0;
  s.bearFont = &lv_font_unscii_16;
  s.bearRmax = SW_SAFE_R - 3;  // far corner <= 226
  s.bearMaj = CYD32_SONAR_G4; s.bearMin = CYD32_SONAR_G3;
  s.lineW = 2; s.underW = 4;
  s.sweep = true;
  s.echoR = SW_ECHO_R;
  if (sc == ui::BOOT) {
    for (int i = 0; i < 3; i++) s.rings[i] = sw_boot_ring_r[i];
    s.rim = sw_boot_ring_r[3];
    s.rimW = 1;
    s.ringCol = CYD32_SONAR_G1;
    s.crossR = s.rim;
    s.bearR = SW_BOOT_LABEL_R;
    s.bearMin = CYD32_SONAR_G2;
    s.bearSkip = (1u << 3) | (1u << 9);  // 090 / 270
  } else {
    for (int i = 0; i < 3; i++) s.rings[i] = sw_sonar_ring_r[i];
    s.rim = sw_sonar_ring_r[3];
    s.rimW = 2;
    if (sc == ui::SONAR) {
      // Rings are RSSI steps (rssi_track.h): ring 1 = -50 dBm becomes the dotted
      // CLOSE ring, plus a VERY CLOSE ring at -42 dBm.
      s.rings[0] = 0;
      s.closeR = sw_sonar_ring_r[0];
      s.veryCloseR = (int16_t)(s.rim * (-35 - rssi::kVeryCloseDbm) / 60);
    }
    s.ringCol = CYD32_SONAR_G2;
    s.bearR = SW_LABEL_R;
    s.keyTicks = false;  // A / B key tags are drawn by the chrome at 310 / 050
    s.bearSkip = 0;
    s.bearSkip |= (1u << 5) | (1u << 6) | (1u << 7);  // 150 / 180 / 210 under the tab band
    s.skip0 = SW_TAB_BRG0 + 5; s.skip1 = SW_TAB_BRG1 - 5;  // no ticks showing through the tab gaps
    if (sc == ui::SONAR) {
      s.crossR = SW_CROSS_R;
      s.idFont = &lv_font_unscii_16;
      s.boxSize = SW_TARGET_BOX;
      s.boxW = 2;
    } else {  // WARDRIVING: RSSI rings, no crosshair
      s.idFont = &lv_font_montserrat_16;
      s.echoR = 3;
      s.boxSize = 22;
      s.boxW = 2;
    }
  }
  return s;
}
lv_obj_t *txt(const char *t, const lv_font_t *f, uint16_t col, int y, int dx = 0) {
  lv_obj_t *l = label(content, t, f, col);
  lv_obj_align(l, LV_ALIGN_TOP_MID, dx, y);
  return l;
}

// V3 effect, kept cheap: a 1 px scanline walking down the screen (two rows
// invalidated per frame) and, every 1.5-3 s, a 100 ms burst that slides the
// logo and the title 2-3 px in opposite directions.
void fxTick(lv_timer_t *) {
  const uint32_t now = lv_tick_get();
  if (scanLine) {
    scanY = (int16_t)(scanY + 4);
    if (scanY > CY + 180) scanY = CY - 180;
    lv_obj_set_y(scanLine, scanY);
  }
  if (!bootLogo || !bootTitle) return;
  const int lx = CX - CYD32_SW_BOOT_LOGO.header.w / 2, tx = CX - img_cyd32_title_sw.header.w / 2;
  if (fxEnd && now >= fxEnd) {
    fxEnd = 0;
    lv_obj_set_x(bootLogo, lx);
    lv_obj_set_x(bootTitle, tx);
    if (scanLine) lv_obj_set_style_bg_color(scanLine, C(CYD32_SONAR_G3), 0);
  } else if (!fxEnd && now >= fxNext) {
    const uint32_t r = mix(now);
    const int d = (r & 1) ? 2 : 3, sgn = (r & 2) ? 1 : -1;
    fxEnd = now + 100;
    fxNext = now + 1500 + r % 1500;
    lv_obj_set_x(bootLogo, lx - sgn * d);
    lv_obj_set_x(bootTitle, tx + sgn * d);
    if (scanLine) lv_obj_set_style_bg_color(scanLine, C(CYD32_SONAR_G4), 0);
  }
}

// --- boot -----------------------------------------------------------------
void buildBoot() {
  radarObj = radar::create(content, 0, 0, CYD32_SCREEN_W, CYD32_SCREEN_H, swStyle(ui::BOOT));
  bootLogo = lv_image_create(content);
  lv_image_set_src(bootLogo, &CYD32_SW_BOOT_LOGO);
  lv_obj_set_pos(bootLogo, CX - CYD32_SW_BOOT_LOGO.header.w / 2, SW_BOOT_LOGO_Y);
  bootTitle = lv_image_create(content);
  lv_image_set_src(bootTitle, &img_cyd32_title_sw);
  lv_obj_set_pos(bootTitle, CX - img_cyd32_title_sw.header.w / 2, SW_BOOT_TITLE_Y);
  txt("DEFENSIVE SONAR", &lv_font_unscii_16, CYD32_SONAR_G4, SW_BOOT_SUBTITLE_Y);
  txt("STOPWATCH", &lv_font_montserrat_18, CYD32_SONAR_G3, SW_BOOT_DEVICE_Y - 8);
  bootMsg[0] = txt("BLE --", &lv_font_montserrat_18, CYD32_SONAR_G2, 292, -82);
  bootMsg[1] = txt("WIFI --", &lv_font_montserrat_18, CYD32_SONAR_G2, 292, 0);
  bootMsg[2] = txt("RID --", &lv_font_montserrat_18, CYD32_SONAR_G2, 292, 82);
  bootLoad = txt("LOAD 0%", &lv_font_montserrat_18, CYD32_SONAR_G3, 328);
  txt(CYD32_VERSION, &lv_font_montserrat_16, CYD32_SONAR_G2, 352);
  scanLine = box(content, CX - 180, CY - 180, 360, 1, CYD32_SONAR_G3);
  lv_obj_set_style_bg_opa(scanLine, 56, 0);  // style bg opacity, not object opacity: no layer
  scanY = CY - 180;
  fxNext = lv_tick_get() + 1200;
  fxEnd = 0;
  fxTimer = lv_timer_create(fxTick, 50, nullptr);
}

// --- sonar ----------------------------------------------------------------
void refreshSonarContacts();
void refreshSonar();
void selectEntry(const det::Entry &e);
void sonarTick(lv_timer_t *) { refreshSonarContacts(); }
void stepSonarMode(int step) {
  det::setSonarCat(det::nextCat(det::sonarCat(), step));
  refreshSonar();
}
// Scope gestures, both decided on RELEASED (no CLICKED handler, so a swipe
// never also opens DETAILS): horizontal swipe (|dx| > 40 px, mostly
// horizontal) = sonar mode (left: next, right: previous); a tap (< 14 px of
// movement) on a contact opens its DETAILS. The tab band is its own object
// above the scope and keeps its taps.
lv_point_t pressPt;
bool pressOn = false;
void onScopePress(lv_event_t *) { lv_indev_get_point(lv_indev_active(), &pressPt); pressOn = true; }
void onScopeRelease(lv_event_t *) {
  if (!pressOn) return;
  pressOn = false;
  lv_point_t p;
  lv_indev_get_point(lv_indev_active(), &p);
  const int mx = p.x - pressPt.x, my = p.y - pressPt.y;
  const int ax = mx < 0 ? -mx : mx, ay = my < 0 ? -my : my;
  const int dx = p.x - CX, dy = p.y - CY;
  const int r2 = dx * dx + dy * dy;
  const int brg = radar::bearingOf(dx, dy);
  // Next mode is the touch arc on the right rim (bearing 90..128), not a key.
  if (ax < 18 && ay < 18 && brg >= 90 && brg <= 128 && r2 > 155 * 155 && r2 < 210 * 210) {
    stepSonarMode(1);
    return;
  }
  if (ax > 40 && ax * 2 > ay * 3) { stepSonarMode(mx < 0 ? 1 : -1); return; }
  if (ax > 14 || ay > 14 || !sonarRc) return;
  const int x = dx, y = dy;
  int best = -1, bd = 30 * 30;
  for (int i = 0; i < sonarN; i++) {
    const int dx = sonarRc[i].dx - x, dy = sonarRc[i].dy - y, d = dx * dx + dy * dy;
    if (d < bd) { bd = d; best = i; }
  }
  if (best < 0) return;
  selectEntry(sonarEnt[best]);
  ui::show(ui::DETAILS);
}
lv_obj_t *attnLbl = nullptr, *modeArc = nullptr;
uint32_t attnSince = 0;
int attnIdx = 0;
void buildSonar() {
  radarObj = radar::create(content, 0, 0, CYD32_SCREEN_W, CYD32_SCREEN_H, swStyle(ui::SONAR));
  txt("SONAR  RX ONLY", &lv_font_montserrat_18, CYD32_SONAR_G4, 72);
  // W / B / R counters on one row below the status line, under the A / B
  // captions at 310 / 050.
  hudW = label(content, "W 0", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_align(hudW, LV_ALIGN_TOP_MID, -62, 146);
  hudB = label(content, "B 0", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_align(hudB, LV_ALIGN_TOP_MID, 0, 146);
  hudR = label(content, "R 0", &lv_font_montserrat_16, CYD32_SONAR_DRONE);
  lv_obj_align(hudR, LV_ALIGN_TOP_MID, 62, 146);
  hudSel = label(content, "", &lv_font_montserrat_18, CYD32_SONAR_DRONE);
  lv_obj_align(hudSel, LV_ALIGN_TOP_RIGHT, -112, 284);
  hudSel2 = label(content, "", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_align(hudSel2, LV_ALIGN_TOP_RIGHT, -112, 306);
  txt("ANGLE INDICATIVE", &lv_font_montserrat_16, CYD32_SONAR_G2, 334);
  // Sonar mode: swipe the scope, or tap the MODE arc on the right. Keys do not
  // change the mode. Display and beep filter only.
  hudMode = label(content, "", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_align(hudMode, LV_ALIGN_TOP_MID, 0, 120);
  attnLbl = label(content, "nothing notable", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_set_width(attnLbl, 220);
  lv_obj_set_style_text_align(attnLbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(attnLbl, LV_ALIGN_TOP_MID, 0, 168);
  // Touch arc: next sonar mode. Not clickable itself; onScopeRelease hit-tests it.
  modeArc = lv_arc_create(content);
  lv_obj_set_size(modeArc, 400, 400);
  lv_obj_center(modeArc);
  lv_arc_set_bg_angles(modeArc, 0, 38);  // LVGL 0 = bearing 90, clockwise toward the tab band
  lv_obj_set_style_arc_width(modeArc, 16, LV_PART_MAIN);
  lv_obj_set_style_arc_color(modeArc, C(CYD32_SONAR_G3), LV_PART_MAIN);
  lv_obj_remove_style(modeArc, nullptr, LV_PART_KNOB);
  lv_obj_remove_style(modeArc, nullptr, LV_PART_INDICATOR);
  lv_obj_remove_flag(modeArc, LV_OBJ_FLAG_CLICKABLE);
  int16_t ax, ay;
  radar::polar(176, 108, ax, ay);
  lv_obj_t *ml = label(content, "MODE", &lv_font_montserrat_14, CYD32_SONAR_G4);
  lv_obj_set_pos(ml, CX + ax - 18, CY + ay - 8);
  hudBeep = label(content, "BEEP ON", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_set_pos(hudBeep, 112, 284);
  lv_obj_add_flag(radarObj, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(radarObj, LV_OBJ_FLAG_PRESS_LOCK);
  lv_obj_remove_flag(radarObj, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(radarObj, onScopePress, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(radarObj, onScopeRelease, LV_EVENT_RELEASED, nullptr);
  pressOn = false;
  // Positions refresh at 10 Hz (RSSI is smoothed per packet in det::report).
  sonarTimer = lv_timer_create(sonarTick, 100, nullptr);
}
// The curved tab band covers r >= SW_TAB_R0 between SW_TAB_BRG0 and SW_TAB_BRG1:
// far echoes (and their trail) in that sector are pulled in just above it.
void keepClearOfTabs(radar::Contact &c) {
  auto pull = [](int16_t &dx, int16_t &dy) {
    const int b = radar::bearingOf(dx, dy);
    if (b < SW_TAB_BRG0 - 6 || b > SW_TAB_BRG1 + 6) return;
    const int rMax = SW_TAB_R0 - 2 * SW_ECHO_R - 4;
    const int r2 = dx * dx + dy * dy;
    if (r2 <= rMax * rMax) return;
    int r = 1;
    while ((r + 1) * (r + 1) <= r2) r++;
    dx = (int16_t)(dx * rMax / r);
    dy = (int16_t)(dy * rMax / r);
  };
  pull(c.dx, c.dy);
  for (int k = 0; k < c.tn; k++) pull(c.tdx[k], c.tdy[k]);
}
// Radius = smoothed RSSI (ring 1 = -50 dBm, dotted CLOSE ring), angle = the
// indicative bearing (a hash of the address, the same on every CYD32 device).
// There is no direction finding.
void refreshSonarContacts() {
  if (!radarObj || !sonarEnt || !sonarRc) return;
  radar::Contact *rc = sonarRc;
  const uint32_t now = lv_tick_get();
  sonarN = det::snapshot(sonarEnt, kSonarMax, det::sonarCat());
  const radar::Style s = swStyle(ui::SONAR);
  int sel = -1, best = -100000, labels = 0;
  for (int i = 0; i < sonarN; i++) {
    // Selected: the tracked target if visible, else strongest drone, else strongest contact.
    const int score = (hasTracked && sonarEnt[i].id == trackedId ? 100000 : 0) + (sonarEnt[i].kind == det::DRONE ? 1000 : 0) + det::smoothed(sonarEnt[i]);
    if (score > best) { best = score; sel = i; }
  }
  for (int i = 0; i < sonarN; i++) {
    uic::toContact(s, sonarEnt[i], now, rc[i]);
    keepClearOfTabs(rc[i]);
    if (i == sel || rc[i].kind == radar::DRONE || labels < 3) {  // fewer IDs: larger font
      uic::tag2(sonarEnt[i].id, rc[i].id);
      if (i != sel) labels++;
    }
  }
  sonarSel = sel;
  radar::setContacts(radarObj, rc, sonarN, sel);
}
void refreshSonar() {
  if (!radarObj) return;
  refreshSonarContacts();
  const det::Counts c = det::counts();
  char t[40];
  if (scanner::wifiFailed()) snprintf(t, sizeof t, "W!");
  else snprintf(t, sizeof t, "W %u", (unsigned)LV_MIN(c.wifi, 9999));
  lv_label_set_text(hudW, t);
  snprintf(t, sizeof t, "B %u", (unsigned)LV_MIN(c.ble, 9999));
  lv_label_set_text(hudB, t);
  snprintf(t, sizeof t, "R %u", (unsigned)LV_MIN(c.drone, 9999));
  lv_label_set_text(hudR, t);
  snprintf(t, sizeof t, "< %s >", det::catName(det::sonarCat()));
  lv_label_set_text(hudMode, t);
  det::Entry ranked[8];
  const int allN = gSnap ? det::snapshot(gSnap, det::kMax) : 0;
  const int nAtt = uic::rankNotable(gSnap, allN, ranked, 8);
  const det::Entry *attn = uic::attentionAt(ranked, nAtt, nowMs, attnSince, attnIdx);
  char line[40];
  uic::attentionText(attn, line, sizeof line);
  if (attnLbl) {
    lv_label_set_text(attnLbl, line);
    lv_obj_set_style_text_color(attnLbl, C(attn && attn->kind == det::DRONE ? CYD32_SONAR_DRONE : CYD32_SONAR_G4), 0);
  }
  lv_obj_set_style_text_color(hudMode, C(det::sonarCat() == det::CAT_ALL ? CYD32_SONAR_G3 : CYD32_SONAR_G4), 0);
  if (beep::enabled()) lv_obj_remove_flag(hudBeep, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(hudBeep, LV_OBJ_FLAG_HIDDEN);
  if (sonarSel >= 0) {
    const det::Entry &e = sonarEnt[sonarSel];
    const bool drone = e.kind == det::DRONE;
    const int sm = det::smoothed(e);
    char tag[3];
    uic::tag2(e.id, tag);
    snprintf(t, sizeof t, "%s %s%s", tag, uic::kindName(e.kind), sm >= rssi::kCloseDbm ? " CLOSE" : "");
    lv_label_set_text(hudSel, t);
    lv_obj_set_style_text_color(hudSel, C(drone ? CYD32_SONAR_DRONE : CYD32_SONAR_G4), 0);
    if (drone) snprintf(t, sizeof t, "RID frame");
    else if (e.kind == det::WIFI) snprintf(t, sizeof t, "%s CH%u  %d", det::isAccessPoint(e) ? "AP" : "CLI", e.channel, sm);
    else snprintf(t, sizeof t, "%dDBM  %03u", sm, (unsigned)e.bearing);
    lv_label_set_text(hudSel2, t);
  } else {
    lv_label_set_text(hudSel, "NO CONTACT");
    lv_obj_set_style_text_color(hudSel, C(CYD32_SONAR_G3), 0);
    lv_label_set_text(hudSel2, "");
  }
}
// Select a device for the DETAILS view (from the sonar or a list).
void selectEntry(const det::Entry &e) { selEnt = e; haveSel = true; }

// --- device detail --------------------------------------------------------
// One device: type, channel, raw and smoothed RSSI with its zone, indicative
// angle, badges, salted id, RSSI history. KEYA = next visible device
// (clockwise), KEYB / TRACK = pin it as the sonar target.
lv_obj_t *detHit;
void onTrack(lv_event_t *) {
  if (haveSel) { trackedId = selEnt.id; hasTracked = true; }
  ui::show(ui::SONAR);
}
void detailsNext() {
  det::Entry *e = gSnap;
  if (!e) return;
  const int n = det::snapshot(e, det::kMax);
  const int i = uic::nextClockwise(e, n, selEnt.id, haveSel);
  if (i < 0) return;
  selectEntry(e[i]);
  histN = 0; histLast = 0;
}
void buildDetails() {
  label(content, "DEVICE DETAIL", &lv_font_montserrat_16, COL_YEL);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_TOP_MID, 0, kTitleY);
  detHit = label(content, "", &lv_font_montserrat_20, COL_YEL);
  lv_obj_align(detHit, LV_ALIGN_TOP_MID, 0, 84);
  detBody = label(content, "", &lv_font_montserrat_16, COL_TEXT);
  lv_obj_set_width(detBody, 270);
  lv_obj_set_style_text_align(detBody, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(detBody, LV_ALIGN_TOP_MID, 0, 112);
  for (int i = 0; i < 16; i++) {
    histBar[i] = box(content, 145 + i * 11, 296, 8, 4, COL_YEL);
    lv_obj_add_flag(histBar[i], LV_OBJ_FLAG_HIDDEN);
  }
  histN = 0; histLast = 0;
  button(content, "TRACK", CX - 50, 306, 100, 44, onTrack, nullptr, COL_CYAN);
}
void refreshDetails() {
  if (!detBody) return;
  if (!haveSel) {
    lv_label_set_text(detHit, "NO TARGET");
    lv_label_set_text(detBody, "Press A for the next device,\nor pick one on the sonar\nor in a dashboard list.");
    return;
  }
  // Keep the selected record fresh from the live (already salted) table.
  det::Entry *e = gSnap;
  const int n = e ? det::snapshot(e, det::kMax) : 0;
  for (int i = 0; i < n; i++) if (e[i].id == selEnt.id && e[i].kind == selEnt.kind) { selEnt = e[i]; break; }
  const bool drone = selEnt.kind == det::DRONE;
  const int sm = det::smoothed(selEnt);
  char hit[32];
  snprintf(hit, sizeof hit, "%s  %s", drone ? "HIT! DRONE" : uic::kindName(selEnt.kind), rssi::zone(sm));
  lv_label_set_text(detHit, hit);
  lv_obj_set_style_text_color(detHit, C(drone ? COL_DRONE : COL_YEL), 0);
  char id[9], tags[32], buf[256];
  privacy::idToStr(selEnt.id, id);
  uic::badgeStrMaker(selEnt.badges, selEnt.maker, tags, sizeof tags, true);
  char ch[12] = "";
  if (selEnt.kind == det::WIFI) snprintf(ch, sizeof ch, "  CH %u", selEnt.channel);
  if (drone) {
    snprintf(buf, sizeof buf, "RID frame\nRSSI %d  AVG %d dBm\nTAGS %s\nID %s  %lu s ago", selEnt.rssi, sm, tags[0] ? tags : "-", id,
             (unsigned long)((nowMs - selEnt.lastSeen) / 1000));
  } else {
    snprintf(buf, sizeof buf,
             "%s%s\nRSSI %d  AVG %d dBm\nANGLE %03u (indicative)\nTAGS %s\nID %s  %lu s ago",
             det::isAccessPoint(selEnt) ? "WIFI AP" : uic::kindName(selEnt.kind), ch, selEnt.rssi, sm, (unsigned)selEnt.bearing,
             tags[0] ? tags : "-", id, (unsigned long)((nowMs - selEnt.lastSeen) / 1000));
  }
  lv_label_set_text(detBody, buf);
  if (!histLast || nowMs - histLast >= 1000) {
    histLast = nowMs;
    if (histN < 16) hist[histN++] = (int8_t)sm;
    else { memmove(hist, hist + 1, 15); hist[15] = (int8_t)sm; }
  }
  for (int i = 0; i < 16; i++) {
    if (i >= histN) { lv_obj_add_flag(histBar[i], LV_OBJ_FLAG_HIDDEN); continue; }
    int h = 100 + hist[i];
    if (h < 4) h = 4;
    if (h > 40) h = 40;
    lv_obj_set_height(histBar[i], h);
    lv_obj_set_y(histBar[i], 300 - h);
    lv_obj_set_style_bg_color(histBar[i], C(drone ? COL_DRONE : COL_YEL), 0);
    lv_obj_remove_flag(histBar[i], LV_OBJ_FLAG_HIDDEN);
  }
}

// --- wardriving (signal only) ---------------------------------------------
// No route, no distance, no GPS. Radius = RSSI (stronger = closer to the
// centre); the angle is the indicative bearing (bearing.h, the same as on the
// sonar). It is NOT a direction: there is no direction finding.
void buildWardriving() {
  wardriving::start();
  radarObj = radar::create(content, 0, 0, CYD32_SCREEN_W, CYD32_SCREEN_H, swStyle(ui::WARDRIVING));
  txt("WARDRIVING", &lv_font_montserrat_18, CYD32_SONAR_G4, 72);
  for (int i = 0; i < 4; i++) {
    char t[8];
    snprintf(t, sizeof t, "%d", sw_ward_ring_dbm[i]);
    lv_obj_t *l = label(content, t, &lv_font_montserrat_16, CYD32_SONAR_G3);
    lv_obj_set_pos(l, CX + SW_WARD_RSSI_R(sw_ward_ring_dbm[i]) - 26, CY - 20);
  }
  wdCnt[0] = label(content, "AP 0", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_align(wdCnt[0], LV_ALIGN_TOP_MID, -70, 146);
  wdCnt[1] = label(content, "BLE 0", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_align(wdCnt[1], LV_ALIGN_TOP_MID, 0, 146);
  wdCnt[2] = label(content, "RID 0", &lv_font_montserrat_16, CYD32_SONAR_DRONE);
  lv_obj_align(wdCnt[2], LV_ALIGN_TOP_MID, 70, 146);
  // REC indicator: G4 ring + dot (not yellow, not red).
  lv_obj_t *ring = box(content, 139, 304, 15, 15, CYD32_SONAR_BG_SW);
  lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_color(ring, C(CYD32_SONAR_G4), 0);
  lv_obj_set_style_border_width(ring, 1, 0);
  wdRecDot = box(content, 144, 309, 5, 5, CYD32_SONAR_G4);
  lv_obj_set_style_radius(wdRecDot, LV_RADIUS_CIRCLE, 0);
  wdRecLbl = label(content, "REC", &lv_font_montserrat_18, CYD32_SONAR_G4);
  lv_obj_set_pos(wdRecLbl, 160, 301);
  wdTimerLbl = label(content, "00:00:00", &lv_font_montserrat_18, CYD32_SONAR_G4);
  lv_obj_set_pos(wdTimerLbl, 210, 301);
  txt("RAM LOG  RSSI  NO GPS", &lv_font_montserrat_16, CYD32_SONAR_G3, 328);
}
void refreshWardriving() {
  if (!radarObj) return;
  const int n = wardriving::count();
  const wardriving::Rec *rec = wardriving::records();
  if (!wardRc || !rec) return;
  radar::Contact *rc = wardRc;
  const int show = n < radar::kMaxContacts ? n : radar::kMaxContacts;
  int sel = -1;
  for (int i = 0; i < show; i++) {
    const wardriving::Rec &r = rec[n - show + i];
    radar::Contact &c = rc[i];
    memset(&c, 0, sizeof c);
    int rad = SW_WARD_RSSI_R(r.rssi);
    if (rad < 8) rad = 8;
    if (rad > 190) rad = 190;  // 6 px inside the 196 px rim
    radar::polar(rad, r.bearing, c.dx, c.dy);  // same indicative bearing as the sonar
    keepClearOfTabs(c);
    c.kind = r.kind == det::DRONE ? radar::DRONE : r.kind == det::BLE ? radar::BLE : radar::WIFI;
    c.r = c.kind == radar::DRONE ? 4 : c.kind == radar::BLE ? 2 : 3;
    c.seed = mix(r.id);
    if (c.kind == radar::DRONE && (sel < 0 || r.rssi > rec[n - show + sel].rssi)) sel = i;
  }
  if (sel >= 0) snprintf(rc[sel].id, sizeof rc[sel].id, "RID %d", rec[n - show + sel].rssi);
  radar::setContacts(radarObj, rc, show, sel);
  char t[20];
  const int ap = wardriving::countKind(det::WIFI);
  const int ble = wardriving::countKind(det::BLE);
  const int rid = wardriving::countKind(det::DRONE);
  snprintf(t, sizeof t, "AP %d", LV_MIN(ap, 9999)); lv_label_set_text(wdCnt[0], t);
  snprintf(t, sizeof t, "BLE %d", LV_MIN(ble, 9999)); lv_label_set_text(wdCnt[1], t);
  snprintf(t, sizeof t, "RID %d", LV_MIN(rid, 9999)); lv_label_set_text(wdCnt[2], t);
  const uint32_t ms = wardriving::sessionMs();
  const uint32_t s = ms / 1000;
  snprintf(t, sizeof t, "%02lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)((s / 60) % 60), (unsigned long)(s % 60));
  lv_label_set_text(wdTimerLbl, t);
  const bool on = wardriving::active();
  lv_label_set_text(wdRecLbl, on ? "REC" : "---");
  if (on) lv_obj_remove_flag(wdRecDot, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(wdRecDot, LV_OBJ_FLAG_HIDDEN);
}

// --- OTA (LAN update session) ---------------------------------------------
// OTA gesture: press and hold the button for ota_portal::kHoldMs (touch).
// Releasing early does nothing; the label counts down while the finger stays.
uint32_t holdT0 = 0;
bool holdFired = false;
constexpr const char *kHoldTxt = "Hold 3 s to open";
void onHoldOpen(lv_event_t *e) {
  const lv_event_code_t c = lv_event_get_code(e);
  lv_obj_t *l = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
  if (c == LV_EVENT_PRESSED) {
    holdT0 = lv_tick_get();
    holdFired = false;
  } else if (c == LV_EVENT_PRESSING && !holdFired) {
    const uint32_t el = lv_tick_elaps(holdT0);
    if (el >= ota_portal::kHoldMs) { holdFired = true; updateReq = true; lv_label_set_text(l, "Opening..."); return; }
    char t[24];
    snprintf(t, sizeof t, "Keep holding... %lu", (unsigned long)((ota_portal::kHoldMs - el + 999) / 1000));
    lv_label_set_text(l, t);
  } else if ((c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) && !holdFired) {
    lv_label_set_text(l, kHoldTxt);
  }
}
void buildUpdateConfirm() {
  label(content, "OTA UPDATE", &lv_font_montserrat_16, COL_YEL);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_TOP_MID, 0, kTitleY);
  const bool ready = ota_wifi::configured();
  lv_obj_t *s = label(content,
                      ready ? "LAN update - unsigned,\n"
                              "for your own devices.\n\n"
                              "Scanning stops and the device\n"
                              "joins the Wi-Fi network set\n"
                              "over USB for 5 minutes. Upload\n"
                              "from a computer on the same\n"
                              "network with the on-screen token."
                            : "No Wi-Fi network set.\n\n"
                              "On the USB serial console send:\n"
                              "ota-wifi ssid <network name>\n"
                              "ota-wifi pass <passphrase>\n\n"
                              "Then open this screen again.",
                      &lv_font_montserrat_16, COL_TEXT);
  lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(s, LV_ALIGN_CENTER, 0, -36);
  if (!ready) return;
  holdFired = false;
  lv_obj_t *b = button(content, kHoldTxt, CX - 100, 300, 200, 44, nullptr, nullptr, COL_HIT);
  lv_obj_add_event_cb(b, onHoldOpen, LV_EVENT_ALL, nullptr);
}
void onCloseSession(lv_event_t *) { cancelReq = true; }
void buildOta() {
  otaConfirm = nullptr;
  label(content, "LAN UPDATE", &lv_font_montserrat_16, COL_YEL);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_TOP_MID, 0, kTitleY);
  for (int i = 0; i < 17; i++) {
    const float a = (-90.f + i * (360.f / 17.f)) * PI / 180.f;
    const int x = CX + (int)(150.f * cosf(a)) - 8;
    const int y = CY + (int)(150.f * sinf(a)) - 16;
    otaSeg[i] = box(content, x, y, 16, 32, COL_DIM);
    lv_obj_set_style_radius(otaSeg[i], 3, 0);
    lv_obj_add_flag(otaSeg[i], LV_OBJ_FLAG_HIDDEN);
  }
  label(content, "TOKEN", &lv_font_montserrat_16, COL_YEL);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_TOP_MID, 0, 84);
  otaToken = label(content, "", &lv_font_montserrat_24, COL_TEXT);
  lv_obj_align(otaToken, LV_ALIGN_TOP_MID, 0, 106);
  otaInfo = label(content, "", &lv_font_montserrat_16, COL_TEXT);
  lv_obj_set_width(otaInfo, 280);
  lv_obj_set_style_text_align(otaInfo, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(otaInfo, LV_ALIGN_TOP_MID, 0, 148);
  otaPct = label(content, "", &lv_font_montserrat_24, COL_YEL);
  lv_obj_align(otaPct, LV_ALIGN_TOP_MID, 0, 238);
  otaMsg = label(content, "", &lv_font_montserrat_16, COL_CYAN);
  lv_obj_set_width(otaMsg, 280);
  lv_obj_set_style_text_align(otaMsg, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(otaMsg, LV_ALIGN_TOP_MID, 0, 274);
  otaClose = button(content, "Close", CX - 70, 330, 140, 44, onCloseSession, nullptr, COL_OK);
}
void onDowngrade(lv_event_t *e) { ota_portal::confirmDowngrade(lv_event_get_user_data(e) != nullptr); }
void refreshOta() {
  const ota_portal::State &st = ota_portal::state();
  const bool ask = st.phase == ota_portal::AWAIT_CONFIRM;
  if (ask && !otaConfirm) {
    otaConfirm = box(content, 40, 70, 386, 326, COL_BG);
    lv_obj_set_style_radius(otaConfirm, LV_RADIUS_CIRCLE, 0);
    lv_obj_t *t = label(otaConfirm, "DOWNGRADE", &lv_font_montserrat_20, COL_HIT);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 50);
    lv_obj_t *m = label(otaConfirm, st.msg, &lv_font_montserrat_16, COL_TEXT);
    lv_obj_align(m, LV_ALIGN_TOP_MID, 0, 90);
    button(otaConfirm, "Cancel", 50, 200, 130, 48, onDowngrade, nullptr, COL_OK);
    button(otaConfirm, "Install", 206, 200, 130, 48, onDowngrade, (void *)1, COL_HIT);
  } else if (!ask && otaConfirm) {
    lv_obj_delete(otaConfirm); otaConfirm = nullptr;
  }
  lv_label_set_text(otaToken, st.token[0] ? st.token : "----------");
  char t[160];
  snprintf(t, sizeof t, "Wi-Fi %.32s\n%s%s%s\n%lu:%02lu left  %lu KB\nbad tokens %u/%u", st.ssid,
           st.ip[0] ? "http://" : "joining...", st.ip, st.ip[0] ? "/update" : "",
           (unsigned long)st.remainingS / 60, (unsigned long)st.remainingS % 60, (unsigned long)st.received / 1024,
           (unsigned)st.badTokens, (unsigned)ota_portal::kMaxBadTokens);
  lv_label_set_text(otaInfo, t);
  const bool flashing = st.received > 0 && st.phase != ota_portal::WAITING && st.phase != ota_portal::CONNECTING;
  const int pct = st.expected ? (int)(100.0 * st.received / st.expected) : 0;
  const int lit = pct * 17 / 100;
  for (int i = 0; i < 17; i++) {
    if (flashing) lv_obj_remove_flag(otaSeg[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(otaSeg[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(otaSeg[i], C(i < lit ? COL_YEL : COL_DIM), 0);
  }
  char p[8];
  snprintf(p, sizeof p, "%d%%", pct);
  lv_label_set_text(otaPct, flashing ? p : "");
  lv_label_set_text(otaMsg, st.msg);
  lv_obj_set_style_text_color(otaMsg, C(st.phase == ota_portal::FAILED || st.phase == ota_portal::CLOSED ? COL_HIT :
                                        st.phase == ota_portal::SUCCESS ? COL_OK : COL_CYAN), 0);
  const bool closable = st.phase == ota_portal::CONNECTING || st.phase == ota_portal::WAITING || st.phase == ota_portal::FAILED;
  if (closable) lv_obj_remove_flag(otaClose, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(otaClose, LV_OBJ_FLAG_HIDDEN);
}

// --- creature -------------------------------------------------------------
float backEase(float t) {
  if (t <= 0) return 0;
  if (t >= 1) return 1;
  const float s = 1.70158f;
  t -= 1.f;
  return t * t * ((s + 1.f) * t + s) + 1.f;
}
void i4Roll(uint8_t *buf, int8_t dx, int8_t dy) {
  if (dy) {
    uint8_t *tmp = rgb64;
    memcpy(tmp, buf, kI4Size);
    for (int y = 0; y < kSpr; y++) {
      const int sy = (y - dy) & (kSpr - 1);
      memcpy(buf + y * 32, tmp + sy * 32, 32);
    }
  }
  if (!dx) return;
  for (int y = 0; y < kSpr; y++) {
    uint8_t *row = buf + y * 32;
    uint8_t pix[kSpr], out[kSpr];
    for (int x = 0; x < kSpr; x++) {
      const uint8_t b = row[x / 2];
      pix[x] = (x & 1) ? (uint8_t)(b & 0x0f) : (uint8_t)(b >> 4);
    }
    for (int x = 0; x < kSpr; x++) out[x] = pix[(x - dx) & (kSpr - 1)];
    for (int x = 0; x < kSpr; x += 2) row[x / 2] = (uint8_t)((out[x] << 4) | out[x + 1]);
  }
}
void i4Blit(uint8_t *dst, int x, int y, int w, int h, const uint8_t *packed, bool skip0) {
  const int sw = (w + 1) / 2;
  for (int j = 0; j < h; j++) {
    for (int i = 0; i < w; i++) {
      uint8_t v = packed[j * sw + i / 2];
      v = (i & 1) ? (uint8_t)(v & 0x0f) : (uint8_t)(v >> 4);
      if (skip0 && !v) continue;
      const int X = x + i, Y = y + j;
      if ((unsigned)X >= kSpr || (unsigned)Y >= kSpr) continue;
      uint8_t *d = &dst[Y * 32 + X / 2];
      *d = (X & 1) ? (uint8_t)((*d & 0xF0) | v) : (uint8_t)((*d & 0x0F) | (v << 4));
    }
  }
}
size_t deltaSlice(const cyd32_anim_t *a, uint16_t idx) {
  if (!a || !a->off || !a->delta || a->n < 2 || idx >= (uint16_t)(a->n - 1)) return 0;
  const uint32_t start = a->off[idx];
  const uint32_t next = (idx + 1u < (uint16_t)(a->n - 1)) ? (uint32_t)a->off[idx + 1] : a->dlen;
  if (next < start || start > a->dlen || next > a->dlen) return 0;
  return (size_t)(next - start);
}
void applyDelta(const uint8_t *d, size_t cap) {
  if (!d || cap < 3) return;
  const int8_t dx = (int8_t)d[0], dy = (int8_t)d[1];
  const uint8_t nrect = d[2];
  const uint8_t *p = d + 3;
  const uint8_t *end = d + cap;
  i4Roll(i4Buf, dx, dy);
  for (uint8_t r = 0; r < nrect; r++) {
    if (p + 4 > end) return;
    const uint8_t x = p[0], y = p[1], w = p[2], h = p[3];
    p += 4;
    const size_t nbytes = (size_t)((w + 1) / 2) * (size_t)h;
    if (p + nbytes > end) return;
    if (w == 0 || h == 0 || x >= kSpr || y >= kSpr ||
        (int)x + (int)w > kSpr || (int)y + (int)h > kSpr) {
      p += nbytes;
      continue;
    }
    i4Blit(i4Buf, x, y, w, h, p, false);
    p += nbytes;
  }
}
void gotoFrame(const cyd32_anim_t *a, uint16_t i) {
  memcpy(i4Buf, a->key, kI4Size);
  if (i >= a->n) i = (uint16_t)(a->n ? a->n - 1 : 0);
  for (uint16_t f = 1; f <= i; f++) applyDelta(a->delta + a->off[f - 1], deltaSlice(a, (uint16_t)(f - 1)));
  animFrame = i;
}
void decodeRgb(const uint8_t *src, const uint32_t *pal) {
  uint16_t *rgb = (uint16_t *)rgb64;
  uint8_t *alpha = rgb64 + kSpr * kSpr * 2;
  for (int y = 0; y < kSpr; y++) {
    for (int x = 0; x < kSpr; x++) {
      const uint8_t b = src[y * 32 + x / 2];
      const uint8_t idx = (x & 1) ? (uint8_t)(b & 0x0f) : (uint8_t)(b >> 4);
      const uint32_t c = pal[idx];
      const int o = y * kSpr + x;
      rgb[o] = (uint16_t)((((c >> 16) & 0xF8) << 8) | (((c >> 8) & 0xFC) << 3) | ((c >> 3) & 0x1F));
      alpha[o] = (uint8_t)(c >> 24);
    }
  }
}
void nnScale3() {
  const uint16_t *srgb = (const uint16_t *)rgb64;
  const uint8_t *sa = rgb64 + kSpr * kSpr * 2;
  uint16_t *drgb = (uint16_t *)rgb192;
  uint8_t *da = rgb192 + kBig * kBig * 2;
  for (int y = 0; y < kSpr; y++) {
    for (int x = 0; x < kSpr; x++) {
      const uint16_t p = srgb[y * kSpr + x];
      const uint8_t a = sa[y * kSpr + x];
      for (int dy = 0; dy < kNN; dy++) {
        for (int dx = 0; dx < kNN; dx++) {
          const int o = (y * kNN + dy) * kBig + (x * kNN + dx);
          drgb[o] = p;
          da[o] = a;
        }
      }
    }
  }
}
uint16_t currentZoom() {
  const uint8_t s = creature::size();
  const uint16_t target = CYD32_STAGE_ZOOM[s ? s - 1 : 0];
  if (!growStart) return target;
  const uint32_t dt = nowMs - growStart;
  if (dt >= kGrowMs) { growStart = 0; growFrom = growTo = target; return target; }
  const float u = backEase((float)dt / (float)kGrowMs);
  return (uint16_t)(growFrom + (int)((int)growTo - (int)growFrom) * u);
}
void compose() {
  if (!i4Buf || !rgb64 || !rgb192 || !anim || !creaImg) return;
  // Trait overlays (the flourishes around the sprite) are not drawn. The
  // unlocked traits stay in creature state; the sprite itself is unchanged,
  // including the Cthulhu frames.
  memcpy(i4Draw, i4Buf, kI4Size);
  decodeRgb(i4Draw, anim->pal);
  nnScale3();
  rgbDsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  rgbDsc.header.cf = LV_COLOR_FORMAT_RGB565A8;
  rgbDsc.header.w = kBig;
  rgbDsc.header.h = kBig;
  rgbDsc.header.stride = kBig * 2;
  rgbDsc.data_size = kRgb192;
  rgbDsc.data = rgb192;
  lv_image_cache_drop(&rgbDsc);
  lv_image_set_src(creaImg, &rgbDsc);
  uint16_t z = currentZoom();
  uint16_t zy = z;
  const bool idle = anim && !playingHappy && !playingHatch &&
                    (anim == curSpec->baby_idle || anim == curSpec->adult_idle ||
                     anim == curSpec->cth_idle || anim == curSpec->cth_keys);
  if (idle) {
    const float breath = 0.03f * sinf(nowMs * 0.004f);
    zy = (uint16_t)((float)z * (1.f + breath) + 0.5f);
    if (zy < 1) zy = 1;
  }
  uint16_t fx, fy;  // FEED chomp: squash and stretch
  feed::creatureScale(fx, fy);
  lv_image_set_pivot(creaImg, kBig / 2, kBig);
  lv_image_set_antialias(creaImg, false);
  lv_image_set_scale_x(creaImg, (uint16_t)((uint32_t)z * fx / 256u));
  lv_image_set_scale_y(creaImg, (uint16_t)((uint32_t)zy * fy / 256u));
  lv_obj_invalidate(creaImg);
}
void setAnim(const cyd32_anim_t *a, uint16_t frame = 0) {
  if (!i4Buf || !a) return;
  anim = a;
  gotoFrame(a, frame);
}
void startIdle() {
  playingHappy = false;
  playingHatch = false;
  if (!curSpec) return;
  const uint8_t cth = creature::cthulhuStage();
  if (cth >= 5) setAnim(curSpec->cth_idle, 0);
  else if (cth >= 1) setAnim(curSpec->cth_keys, (uint16_t)(2 * cth - 1));
  else if (creature::size() <= 1) setAnim(curSpec->baby_idle, 0);
  else setAnim(curSpec->adult_idle, 0);
}
void startHappy() {
  if (!curSpec || playingHatch) return;
  if (creature::cthulhuStage() >= 1) return;
  playingHappy = true;
  setAnim(creature::size() <= 1 ? curSpec->baby_happy : curSpec->adult_happy, 0);
}
void animTick(lv_timer_t *t) {
  nowMs = lv_tick_get();
  if (popping && popStart && nowMs - popStart >= kPopMs) { popping = 0; popStart = 0; }
  const bool eggHold = playingHatch && (eggWait || (int32_t)(nowMs - eggHoldUntil) < 0);
  // 120 ms timer (60 ms while FEED squashes the image): every compose is an
  // I4 decode + 3x upscale and the stage-4 image is 288 px, so the screen is
  // redrawn less often, but frames are skipped to keep each clip's speed.
  const uint32_t clipMs = anim && anim->ms ? anim->ms : 50;
  int steps = 1;
  if (lastAdv) {
    steps = (int)((nowMs - lastAdv) / clipMs);
    lastAdv += (uint32_t)steps * clipMs;
    if (steps > 4) { steps = 4; lastAdv = nowMs; }
  } else {
    lastAdv = nowMs;
  }
  for (int k = 0; k < steps; k++) {
    if (!(i4Buf && anim && curSpec && anim->ms && anim != curSpec->cth_keys && !eggHold)) break;
    if ((uint16_t)(animFrame + 1) < anim->n) {
      applyDelta(anim->delta + anim->off[animFrame], deltaSlice(anim, animFrame));
      animFrame++;
    } else if (playingHatch || playingHappy) {
      startIdle();
      break;
    } else {
      memcpy(i4Buf, anim->key, kI4Size);
      animFrame = 0;
    }
  }
  if (feed::consumeChomp()) { creature::addXp(2); reactReq = true; }
  if (reactReq && !playingHatch && !playingHappy) { reactReq = false; startHappy(); }
  compose();
  lv_timer_set_period(t, feed::active() ? kTickMs / 2 : kTickMs);
}
// PET: forget the 25 oldest devices of the 3-minute window (the creature
// shrinks at once, never back to an egg) and +1 XP; the info line says how
// many were forgotten for 1.5 s.
void petCreature() {
  const int k = uic::petForget();
  creature::addXp(1);
  reactReq = true;
  petForgot = k;
  petUntil = lv_tick_get() + 1500;
  ui::refresh();
}
// FEED: the home-made drone flies into the mouth; +2 XP on the chomp.
void startFeed() {
  const int h = kBig * currentZoom() / 256;
  feed::Spec f{};
  f.x0 = CX + 170; f.y0 = 150;
  f.mouthX = CX; f.mouthY = kCreaPY - h * 55 / 100;
  f.arm = 16;
  f.frame = CYD32_SONAR_G5; f.rotor = CYD32_SONAR_G4; f.crumb = CYD32_SONAR_G3; f.text = CYD32_SONAR_G5;
  f.font = &lv_font_montserrat_20;
  feed::start(content, f);
}
// Focused action: G4 fill and background-coloured text, with "B OK" above it.
// The other button is an outline. Short A moves the focus; short B runs it.
void paintCreaFocus() {
  auto paint = [](lv_obj_t *b, lv_obj_t *l, bool on) {
    if (!b || !l) return;
    lv_obj_set_style_bg_color(b, C(on ? CYD32_SONAR_G4 : COL_BG), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(l, C(on ? COL_BG : CYD32_SONAR_G4), 0);
  };
  paint(petBtn, petLbl, creaFocus == 0);
  paint(feedBtn, feedLbl, creaFocus == 1);
  if (okTag) {
    const int x = creaFocus ? (CYD32_SCREEN_W - kCreaBtnX - kCreaBtnW) : kCreaBtnX;
    lv_obj_set_pos(okTag, x, kCreaOkY);
  }
}
void onPet(lv_event_t *) { creaFocus = 0; paintCreaFocus(); petCreature(); }
void onFeed(lv_event_t *) { creaFocus = 1; paintCreaFocus(); startFeed(); }
void confirmCrea() {
  if (creaFocus) startFeed();
  else petCreature();
}
lv_obj_t *creaBtn(const char *t, int x, lv_event_cb_t cb, lv_obj_t **lbl) {
  lv_obj_t *b = box(content, x, kCreaBtnY, kCreaBtnW, kCreaBtnH, COL_BG);
  lv_obj_set_style_border_color(b, C(CYD32_SONAR_G4), 0);
  lv_obj_set_style_border_width(b, 2, 0);
  lv_obj_set_style_radius(b, 0, 0);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *l = label(b, t, &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_center(l);
  if (lbl) *lbl = l;
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  return b;
}
void allocCreature() {
  if (pool) return;
  const size_t need = kI4Size * 2 + kRgb64 + kRgb192;
  pool = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!pool) pool = (uint8_t *)malloc(need);
  if (pool) {
    i4Buf = pool;
    i4Draw = pool + kI4Size;
    rgb64 = pool + kI4Size * 2;
    rgb192 = rgb64 + kRgb64;
  }
}
void freeCreature() {
  if (animTimer) { lv_timer_delete(animTimer); animTimer = nullptr; }
  if (pool) {
    lv_image_cache_drop(&rgbDsc);
    free(pool);
    pool = i4Buf = i4Draw = rgb64 = rgb192 = nullptr;
  }
  anim = nullptr; curSpec = nullptr; playingHappy = playingHatch = false;
}
void buildCreature() {
  curSpec = creature::spec();
  char title[40];
  snprintf(title, sizeof title, "CREATURE // %s", creature::name());
  label(content, title, &lv_font_montserrat_16, COL_WHITE);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_TOP_MID, 0, kTitleY);
  // The sprite stands on a pivot at (CX, kCreaPY): stage 4 (288 px) fits
  // above it, the info lines below, PET / FEED on both sides.
  creaImg = lv_image_create(content);
  lv_obj_set_pos(creaImg, CX - kBig / 2, kCreaPY - kBig);
  allocCreature();
  memset(&rgbDsc, 0, sizeof rgbDsc);
  playingHappy = false;
  reactReq = false;
  eggWait = !creature::hatched();
  if (eggWait || creature::consumeHatched()) {
    // Egg until the first detection; a hatch that happened while another
    // screen was shown still plays once, after a short egg pause.
    playingHatch = true;
    setAnim(curSpec->hatch, 0);
    eggHoldUntil = lv_tick_get() + kEggIdleMs;
  } else {
    startIdle();
  }
  compose();
  creaInfo = label(content, "", &lv_font_montserrat_16, COL_WHITE);
  lv_obj_set_width(creaInfo, 300);
  lv_obj_set_style_text_align(creaInfo, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(creaInfo, LV_ALIGN_TOP_MID, 0, kCreaInfoY);
  // 84x52, 12 px in from each side. Focus starts on PET.
  creaFocus = 0;
  petBtn = creaBtn("PET", kCreaBtnX, onPet, &petLbl);
  feedBtn = creaBtn("FEED", CYD32_SCREEN_W - kCreaBtnX - kCreaBtnW, onFeed, &feedLbl);
  okTag = label(content, "B OK", &lv_font_unscii_16, CYD32_SONAR_G4);
  lv_obj_set_width(okTag, kCreaBtnW);
  lv_obj_set_style_text_align(okTag, LV_TEXT_ALIGN_CENTER, 0);
  paintCreaFocus();
  petUntil = 0;
  flash = box(content, 0, 0, CYD32_SCREEN_W, CYD32_SCREEN_H, COL_TEXT);
  lv_obj_add_flag(flash, LV_OBJ_FLAG_HIDDEN);
  lastUniques = creature::uniqueCount();
  growFrom = growTo = currentZoom();
  lastAdv = 0;
  animTimer = lv_timer_create(animTick, kTickMs, nullptr);
}
void refreshCreature() {
  const uint8_t s = creature::size();
  const uint8_t cth = creature::cthulhuStage();
  const uint32_t next = creature::nextSizeAt();
  const uint32_t near3 = creature::recentCount();
  const uint32_t drones = creature::droneCount();
  char t[192];
  if (s == 0) snprintf(t, sizeof t, "EGG: hatches at the first device\nSEEN IN 3 MIN %lu", (unsigned long)near3);
  else if (next) snprintf(t, sizeof t, "SIZE %u/4  CTHULHU %u/5  XP %lu\n3 MIN %lu  NEXT %lu  RID %lu", s, cth,
                          (unsigned long)creature::xp(), (unsigned long)near3, (unsigned long)next, (unsigned long)drones);
  else snprintf(t, sizeof t, "SIZE %u/4  CTHULHU %u/5  XP %lu\n3 MIN %lu  MAX  RID %lu", s, cth,
                (unsigned long)creature::xp(), (unsigned long)near3, (unsigned long)drones);
  if (petUntil && (int32_t)(nowMs - petUntil) < 0) {
    char l2[40];
    snprintf(l2, sizeof l2, "\nPET: FORGOT %d OLDEST", petForgot);
    char *nl = strchr(t, '\n');
    if (nl) { *nl = 0; strncat(t, l2, sizeof t - strlen(t) - 1); }
  } else {
    petUntil = 0;
  }
  lv_label_set_text(creaInfo, t);
  if (eggWait && creature::hatched()) {  // the egg hatches on screen
    eggWait = false;
    creature::consumeHatched();
    eggHoldUntil = nowMs;
  }
  const uint32_t uniq = creature::uniqueCount();
  if (uniq > lastUniques) { lastUniques = uniq; reactReq = true; }
  if (creature::consumeSizeChanged()) {
    growFrom = growTo;
    growTo = CYD32_STAGE_ZOOM[s ? s - 1 : 0];
    growStart = nowMs ? nowMs : lv_tick_get();
    if (!playingHatch) startIdle();
  }
  if (creature::consumeCthulhuUp()) {
    if (!playingHatch) startIdle();
    ui::show(ui::EVOLUTION);
    return;
  }
  const uint8_t fresh = creature::consumeNewTraits();
  if (fresh) { popping = fresh; popStart = nowMs ? nowMs : lv_tick_get(); }
}

lv_point_precise_t evoRay[12][2];
void buildEvolution() {
  label(content, "EVOLVING!", &lv_font_montserrat_16, COL_YEL);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_TOP_MID, 0, kTitleY);
  for (int i = 0; i < 12; i++) {
    const float a = i * (2 * PI / 12);
    evoRay[i][0] = {(lv_value_precise_t)CX, (lv_value_precise_t)CY};
    evoRay[i][1] = {(lv_value_precise_t)(CX + 200 * cosf(a)), (lv_value_precise_t)(CY + 200 * sinf(a))};
    lv_obj_t *ln = lv_line_create(content);
    lv_line_set_points(ln, evoRay[i], 2);
    lv_obj_set_style_line_color(ln, C(i & 1 ? COL_YEL : COL_DIM), 0);
    lv_obj_set_style_line_width(ln, 10, 0);
  }
  // Reuse the creature compositor for the current form, shown large.
  curSpec = creature::spec();
  creaImg = lv_image_create(content);
  lv_obj_align(creaImg, LV_ALIGN_CENTER, 40, 0);
  allocCreature();
  startIdle();
  compose();
  char t[48];
  snprintf(t, sizeof t, "DRONE #%lu: MUTATION", (unsigned long)creature::droneCount());
  lv_obj_t *boxl = box(content, 93, 300, 280, 40, COL_BG);
  lv_obj_set_style_border_color(boxl, C(COL_CYAN), 0);
  lv_obj_set_style_border_width(boxl, 2, 0);
  lv_obj_t *l = label(boxl, t, &lv_font_montserrat_16, COL_CYAN);
  lv_obj_center(l);
  lastAdv = 0;
  animTimer = lv_timer_create(animTick, kTickMs, nullptr);
}

// --- menu / dashboard / about -------------------------------------------
// MENU: the 6 entries shared with the CYD (ui_common.cpp), six 60 deg
// sectors around a hub, drawn in one DRAW_MAIN callback (no lv_arc widgets:
// their rounded caps drew as overlapping blobs that hid the labels). Idle =
// G1 fill + G2 outline + G4 text, selected = G4 fill + BG text, same language
// as the curved tab band. SONAR is centred at the top, clockwise from there.
constexpr int kMenuR0 = 76, kMenuR1 = 158, kMenuGapDeg = 3;
lv_obj_t *menuObj;
int wedgeAt(int x, int y) {
  const int dx = x - CX, dy = y - CY;
  const int r2 = dx * dx + dy * dy;
  if (r2 < (kMenuR0 - 16) * (kMenuR0 - 16) || r2 > (kMenuR1 + 6) * (kMenuR1 + 6)) return -1;
  const int n = uic::kMenuN;
  const float half = 180.f / (float)n;
  int idx = (int)((radar::bearingOf(dx, dy) + half) * (float)n / 360.f);
  if (idx >= n) idx = 0;
  if (idx < 0) idx = 0;
  return idx;
}
void drawMenu(lv_event_t *e) {
  lv_layer_t *L = lv_event_get_layer(e);
  const float span = 360.f / (float)uic::kMenuN;
  for (int i = 0; i < uic::kMenuN; i++) {
    const bool on = i == menuSel;
    const int lo = (int)(i * span - span / 2.f + kMenuGapDeg / 2.f);
    const int hi = (int)(i * span + span / 2.f - (kMenuGapDeg + 1) / 2.f);
    lv_draw_arc_dsc_t a;
    lv_draw_arc_dsc_init(&a);
    a.center.x = CX; a.center.y = CY;
    a.start_angle = (lo + 270 + 360) % 360; a.end_angle = (hi + 270 + 360) % 360;  // bearing 0 = up, LVGL 0 = 3 o'clock
    a.radius = kMenuR1;
    a.width = kMenuR1 - kMenuR0;
    a.color = C(on ? CYD32_SONAR_G4 : CYD32_SONAR_G1);
    lv_draw_arc(L, &a);
    if (!on) {
      a.width = 1;
      a.color = C(CYD32_SONAR_G2);
      lv_draw_arc(L, &a);
      a.radius = kMenuR0 + 1;
      lv_draw_arc(L, &a);
      lv_draw_line_dsc_t d;
      lv_draw_line_dsc_init(&d);
      d.color = C(CYD32_SONAR_G2);
      d.width = 1;
      const int edges[2] = {lo, hi};
      for (int b : edges) {
        int16_t x0, y0, x1, y1;
        radar::polar(kMenuR0, b, x0, y0);
        radar::polar(kMenuR1, b, x1, y1);
        d.p1.x = CX + x0; d.p1.y = CY + y0; d.p2.x = CX + x1; d.p2.y = CY + y1;
        lv_draw_line(L, &d);
      }
    }
    // Labels sit a little further out at the top and bottom, where the
    // sector is widest horizontally further from the hub.
    const int b = (int)(i * span + 0.5f) % 360;
    const bool vert = b < 12 || (b > 168 && b < 192);
    int16_t tx, ty;
    radar::polar(vert ? (kMenuR0 + kMenuR1) / 2 + 6 : (kMenuR0 + kMenuR1) / 2 + 3, b, tx, ty);
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = strlen(uic::kMenuTxt[i]) >= 8 ? &lv_font_montserrat_14 : strlen(uic::kMenuTxt[i]) > 6 ? &lv_font_montserrat_16 : &lv_font_montserrat_18;
    ld.color = C(on ? COL_BG : CYD32_SONAR_G4);
    // BEEP shows its state (it toggles in place, RAM only, OFF at boot).
    ld.text = uic::kMenuScr[i] == ui::BEEP ? (beep::enabled() ? "BEEP ON" : "BEEP OFF") : uic::kMenuTxt[i];
    ld.align = LV_TEXT_ALIGN_CENTER;
    const lv_area_t ta = {CX + tx - 70, CY + ty - 10, CX + tx + 70, CY + ty + 10};
    lv_draw_label(L, &ld, &ta);
  }
}
void openMenu(int i) {
  if (uic::kMenuScr[i] == ui::BEEP) { beep::toggle(); if (menuObj) lv_obj_invalidate(menuObj); return; }
  ui::show(uic::kMenuScr[i]);
}
// Press highlights the sector under the finger; release on the same sector
// opens it (a slip onto another sector just moves the highlight).
int menuPressed = -1;
void onMenuTouch(lv_event_t *e) {
  lv_point_t p;
  lv_indev_get_point(lv_indev_active(), &p);
  const int w = wedgeAt(p.x, p.y);
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
    if (w >= 0 && w != menuSel) { menuSel = w; lv_obj_invalidate(menuObj); }
    if (code == LV_EVENT_PRESSED) menuPressed = w;
  } else if (code == LV_EVENT_RELEASED) {
    if (w >= 0 && (w == menuPressed || menuPressed < 0)) {
      char t[24];
      snprintf(t, sizeof t, "menu %s", uic::kMenuTxt[w]);
      hw::touchHit(t);
      menuSel = w;
      openMenu(w);
    }
    menuPressed = -1;
  }
}
void buildMenu() {
  menuObj = lv_obj_create(content);
  lv_obj_remove_style_all(menuObj);
  lv_obj_set_size(menuObj, CYD32_SCREEN_W, CYD32_SCREEN_H);
  lv_obj_add_flag(menuObj, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(menuObj, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(menuObj, drawMenu, LV_EVENT_DRAW_MAIN, nullptr);
  lv_obj_add_event_cb(menuObj, onMenuTouch, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(menuObj, onMenuTouch, LV_EVENT_PRESSING, nullptr);
  lv_obj_add_event_cb(menuObj, onMenuTouch, LV_EVENT_RELEASED, nullptr);
  lv_obj_t *hub = box(content, CX - 70, CY - 70, 140, 140, COL_BG);
  lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_color(hub, C(CYD32_SONAR_G3), 0);
  lv_obj_set_style_border_width(hub, 2, 0);
  lv_obj_remove_flag(hub, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *hm = label(hub, "MENU", &lv_font_montserrat_20, CYD32_SONAR_G4);
  lv_obj_align(hm, LV_ALIGN_CENTER, 0, -22);
  lv_obj_t *ha = label(hub, "HOLD A BACK", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_align(ha, LV_ALIGN_CENTER, 0, 4);
  lv_obj_t *hb = label(hub, "HOLD B SONAR", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_align(hb, LV_ALIGN_CENTER, 0, 24);
}

// --- dashboard (DASH tab) ----------------------------------------------------
// Six pages in a cycle: COUNTERS (Wi-Fi / BLE / RID gauges, TRK / META /
// FLOCK badges, ABOUT hub), then one list per page: WIFI, BLE, RID, TAGGED
// (TRK + META + FLOCK), LOG. KEYA short, a horizontal swipe or a tap on the
// title = next page (swipe right = previous); KEYB short or a tap on a row =
// DEVICE DETAIL (KEYB on COUNTERS = ABOUT).
constexpr int kDashPages = 1 + uic::V_COUNT;
const char *kDashName[kDashPages] = {"COUNTERS", "WIFI", "BLE", "RID", "TAGGED", "LOG", "SKIM"};
constexpr int kRowY0 = 100, kRowH = 27, kRowW = 236;
det::LogEvt rowLog[kRows];
void buildRows() {
  rowBox = box(content, CX - kRowW / 2 + 4, kRowY0, kRowW - 8, kRowH, COL_GRID);  // clear of the A/B hints
  lv_obj_set_style_border_color(rowBox, C(CYD32_SONAR_G3), 0);
  lv_obj_set_style_border_width(rowBox, 1, 0);
  lv_obj_add_flag(rowBox, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(rowBox, LV_OBJ_FLAG_CLICKABLE);
  for (int i = 0; i < kRows; i++) {
    rowLbl[i] = label(content, "", &lv_font_montserrat_18, COL_TEXT);
    lv_obj_set_width(rowLbl[i], kRowW);
    lv_label_set_long_mode(rowLbl[i], LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(rowLbl[i], LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(rowLbl[i], LV_ALIGN_TOP_MID, 0, kRowY0 + 3 + i * kRowH);
  }
  emptyLbl = txt("", &lv_font_montserrat_16, CYD32_SONAR_G3, kRowY0 + 60);
}
void fillRows(uic::View v) {
  det::Entry *e = gSnap;
  rowN = 0;
  if (v == uic::V_LOG) {
    rowN = det::logSnapshot(rowLog, kRows);
    for (int i = 0; i < kRows; i++) {
      if (i >= rowN) { lv_label_set_text(rowLbl[i], ""); continue; }
      char tm[8], tag[5], tags[24], t[48];
      uic::mmss(rowLog[i].ms, tm);
      uic::tag4(rowLog[i].id, tag);
      uic::badgeStrMaker(rowLog[i].badges, rowLog[i].maker, tags, sizeof tags);
      snprintf(t, sizeof t, "%s  %s  %s  %d", tm, rowLog[i].kind == det::DRONE ? "RID" : tags, tag, rowLog[i].rssi);
      lv_label_set_text(rowLbl[i], t);
      lv_obj_set_style_text_color(rowLbl[i], C(rowLog[i].kind == det::DRONE ? COL_DRONE : COL_TEXT), 0);
    }
    lv_label_set_text(emptyLbl, rowN ? "" : "NO DRONE OR TAG YET");
    lv_obj_add_flag(rowBox, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  const int n = e ? det::snapshot(e, det::kMax) : 0;
  for (int i = 0; i < n; i++) {
    const det::Entry &x = e[i];
    if (!uic::inView(x, v)) continue;
    // Keep the kRows strongest (smoothed RSSI), strongest first.
    int pos = rowN;
    while (pos > 0 && det::smoothed(rowEnt[pos - 1]) < det::smoothed(x)) pos--;
    if (pos >= kRows) continue;
    for (int k = LV_MIN(rowN, kRows - 1); k > pos; k--) rowEnt[k] = rowEnt[k - 1];
    rowEnt[pos] = x;
    if (rowN < kRows) rowN++;
  }
  if (rowSel >= rowN) rowSel = rowN ? rowN - 1 : 0;
  for (int i = 0; i < kRows; i++) {
    if (i >= rowN) { lv_label_set_text(rowLbl[i], ""); continue; }
    const det::Entry &x = rowEnt[i];
    char tag[5], tags[24], t[48];
    uic::tag4(x.id, tag);
    uic::badgeStrMaker(x.badges, x.maker, tags, sizeof tags);
    const int sm = det::smoothed(x);
    if (v == uic::V_SKIM) snprintf(t, sizeof t, "%s  worth a look, not proof", tag);
    else if (x.kind == det::DRONE) snprintf(t, sizeof t, "%s  %d  RID frame", tag, sm);
    else if (x.kind == det::WIFI) snprintf(t, sizeof t, "%s  %d  %s CH%u  %s", tag, sm, det::isAccessPoint(x) ? "AP" : "CLI", x.channel, tags);
    else snprintf(t, sizeof t, "%s  %d  %s", tag, sm, tags[0] ? tags : (x.badges & sig::RANDOM_ADDR) ? "RND" : "BLE");
    lv_label_set_text(rowLbl[i], t);
    lv_obj_set_style_text_color(rowLbl[i], C(x.kind == det::DRONE ? COL_DRONE : i == rowSel ? CYD32_SONAR_G5 : COL_TEXT), 0);
  }
  if (rowN) {
    lv_obj_remove_flag(rowBox, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(rowBox, kRowY0 + rowSel * kRowH);
  } else {
    lv_obj_add_flag(rowBox, LV_OBJ_FLAG_HIDDEN);
  }
  static const char *const kNone[uic::V_COUNT] = {"NO WI-FI ACCESS POINT", "NO BLE DEVICE", "NO DRONE IN RANGE",
                                                  "NO TRACKER, META OR FLOCK", "", "RIEN A REGARDER"};
  lv_label_set_text(emptyLbl, rowN ? "" : kNone[v]);
}
// Open the device of row i (a log row only if that device is still listed).
void openRow(int i) {
  if (dashPage == 0 || i < 0 || i >= rowN) return;
  if (dashPage - 1 == uic::V_LOG) {
    det::Entry *e = gSnap;
    const int n = e ? det::snapshot(e, det::kMax) : 0;
    for (int k = 0; k < n; k++)
      if (e[k].id == rowLog[i].id) { selectEntry(e[k]); ui::show(ui::DETAILS); return; }
    return;
  }
  rowSel = i;
  selectEntry(rowEnt[i]);
  ui::show(ui::DETAILS);
}
void dashStep(int step) {
  dashPage = (dashPage + step + kDashPages) % kDashPages;
  rowSel = 0;
  ui::show(ui::COUNTERS);
}
// One gesture layer under the rows / gauges (the ABOUT hub sits above it):
// swipe = page, tap on a row = detail. Decided on RELEASED like the sonar.
lv_point_t dashPress;
bool dashPressOn = false;
void onDashGesture(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) { lv_indev_get_point(lv_indev_active(), &dashPress); dashPressOn = true; return; }
  if (code != LV_EVENT_RELEASED || !dashPressOn) return;
  dashPressOn = false;
  lv_point_t p;
  lv_indev_get_point(lv_indev_active(), &p);
  const int mx = p.x - dashPress.x, my = p.y - dashPress.y;
  const int ax = mx < 0 ? -mx : mx, ay = my < 0 ? -my : my;
  if (ax > 40 && ax * 2 > ay * 3) { dashStep(mx < 0 ? 1 : -1); return; }
  if (ax > 14 || ay > 14 || dashPage == 0) return;
  const int i = (p.y - kRowY0) / kRowH;
  if (p.y >= kRowY0 && p.x > CX - kRowW / 2 - 10 && p.x < CX + kRowW / 2 + 10) { hw::touchHit("row"); openRow(i); }
}
void onPageTitle(lv_event_t *) { dashStep(1); }
void onSig(lv_event_t *) { ui::show(ui::ABOUT); }
void buildCounters() {
  lv_obj_t *g = lv_obj_create(content);
  lv_obj_remove_style_all(g);
  lv_obj_set_size(g, CYD32_SCREEN_W, CYD32_SCREEN_H);
  lv_obj_add_flag(g, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(g, LV_OBJ_FLAG_PRESS_LOCK);
  lv_obj_remove_flag(g, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(g, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(g, onDashGesture, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(g, onDashGesture, LV_EVENT_RELEASED, nullptr);
  dashPressOn = false;
  char t[32];
  snprintf(t, sizeof t, "%s  %d/%d", kDashName[dashPage], dashPage + 1, kDashPages);
  pageTitle = label(content, t, &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_align(pageTitle, LV_ALIGN_TOP_MID, 0, kTitleY);
  lv_obj_add_flag(pageTitle, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(pageTitle, 16);
  lv_obj_add_event_cb(pageTitle, onPageTitle, LV_EVENT_CLICKED, nullptr);
  if (dashPage > 0) {
    buildRows();
    txt(dashPage - 1 == uic::V_LOG ? "FIRST SIGHTINGS  MM:SS" : "STRONGEST FIRST  DBM", &lv_font_montserrat_16, CYD32_SONAR_G2, 300);
    return;
  }
  // Three gauge arcs on the full-panel ring, none under the tab band:
  // WIFI 240-300 (left) and BLE 060-120 (right) in bearings; RID is the ring
  // around the hub (the top of the ring is taken by the title and status).
  constexpr int R = 180, W = 12;
  cntArc[0] = mkArc(content, CX - R, CY - R, 2 * R, 240 - 90, 300 - 90, COL_TRACK, CYD32_SONAR_G4, W);
  cntArc[2] = mkArc(content, CX - 56, CY - 56, 112, 0, 360, COL_TRACK, COL_DRONE, 8);  // RID: ring around the hub
  cntArc[1] = mkArc(content, CX - R, CY - R, 2 * R, 60 - 90 + 360, 120 - 90, COL_TRACK, CYD32_SONAR_G4, W);
  for (lv_obj_t *a : cntArc) {
    lv_obj_set_style_arc_rounded(a, false, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, false, LV_PART_INDICATOR);
  }
  cntNum[0] = label(content, "0", &lv_font_montserrat_24, CYD32_SONAR_G5);
  lv_obj_align(cntNum[0], LV_ALIGN_CENTER, -110, -6);
  label(content, "WIFI AP", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_CENTER, -110, 20);
  cntNum[1] = label(content, "0", &lv_font_montserrat_24, CYD32_SONAR_G5);
  lv_obj_align(cntNum[1], LV_ALIGN_CENTER, 110, -6);
  label(content, "BLE", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_CENTER, 110, 20);
  cntNum[2] = label(content, "0", &lv_font_montserrat_24, COL_DRONE);
  lv_obj_align(cntNum[2], LV_ALIGN_CENTER, 0, -100);
  label(content, "RID DRONES", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_CENTER, 0, -74);
  lv_obj_t *hub = box(content, CX - 44, CY - 44, 88, 88, COL_BG);
  lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_color(hub, C(CYD32_SONAR_G3), 0);
  lv_obj_set_style_border_width(hub, 2, 0);
  lv_obj_add_flag(hub, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(hub, C(COL_GRID), LV_STATE_PRESSED);
  lv_obj_add_event_cb(hub, onSig, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *sg = label(hub, "ABOUT", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_center(sg);
  cntBadge = txt("", &lv_font_montserrat_18, CYD32_SONAR_G4, 288);
  cntSub = txt("", &lv_font_montserrat_16, CYD32_SONAR_G3, 314);
}
void refreshCounters() {
  if (dashPage > 0) { fillRows((uic::View)(dashPage - 1)); return; }
  const det::Counts c = det::counts();
  char t[48];
  snprintf(t, sizeof t, "%u", (unsigned)LV_MIN(c.wifi, 9999)); lv_label_set_text(cntNum[0], t);
  snprintf(t, sizeof t, "%u", (unsigned)LV_MIN(c.ble, 9999)); lv_label_set_text(cntNum[1], t);
  snprintf(t, sizeof t, "%u", (unsigned)LV_MIN(c.drone, 9999)); lv_label_set_text(cntNum[2], t);
  auto pct = [](unsigned v) { return v > 40 ? 100 : (int)(v * 100 / 40); };
  lv_arc_set_value(cntArc[0], pct(c.wifi));
  lv_arc_set_value(cntArc[1], pct(c.ble));
  lv_arc_set_value(cntArc[2], pct(c.drone));
  snprintf(t, sizeof t, "TRK %u   META %u   FLOCK %u", (unsigned)c.trk, (unsigned)c.meta, (unsigned)c.flock);
  lv_label_set_text(cntBadge, t);
  snprintf(t, sizeof t, "3 MIN %u   24 H %u", (unsigned)c.recent3m, (unsigned)c.unique24h);
  lv_label_set_text(cntSub, t);
}
lv_obj_t *aboutWifi = nullptr;
void buildAbout() {
  label(content, "ABOUT", &lv_font_montserrat_16, COL_YEL);
  lv_obj_align(lv_obj_get_child(content, -1), LV_ALIGN_TOP_MID, 0, kTitleY);
  char t[480];
  snprintf(t, sizeof t,
           "CYD32 passive RF sonar (RX only)\n"
           "Version %s\nCommit %s\nLicence %s\nTarget %s\n"
           "Radio 2.4 GHz only\n"
           "OTA unsigned, LAN only\n%s\n"
           "ABSOLUTELY NO WARRANTY.",
           CYD32_VERSION, CYD32_COMMIT, CYD32_LICENSE, CYD32_TARGET,
           CYD32_SOURCE_URL);
  lv_obj_t *l = label(content, t, &lv_font_montserrat_16, COL_TEXT);
  lv_obj_set_width(l, 340);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 84);
  // Wi-Fi bring-up status (scanner::wifiDiag), refreshed: OK, or the real
  // esp_err_t, the failing step and the next 30 s retry; RAM at the last try.
  aboutWifi = label(content, "", &lv_font_montserrat_16, CYD32_SONAR_G4);
  lv_obj_set_width(aboutWifi, 300);
  lv_obj_set_style_text_align(aboutWifi, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(aboutWifi, LV_ALIGN_TOP_MID, 0, 268);
}
void refreshAbout() {
  if (!aboutWifi) return;
  const scanner::WifiDiag d = scanner::wifiDiag();
  char t[140];
  if (d.ready)
    snprintf(t, sizeof t, "WIFI OK  #%u\nRAM %uK  MAX %uK  DMA %uK", (unsigned)d.attempts, (unsigned)(d.freeInt / 1024),
             (unsigned)(d.largestInt / 1024), (unsigned)(d.largestDma / 1024));
  else
    snprintf(t, sizeof t, "WIFI ERR 0x%x %s #%u  RETRY %us\n%s\nRAM %uK  MAX %uK  DMA %uK", (unsigned)d.err,
             d.step[0] ? d.step : "-", (unsigned)d.attempts, (unsigned)((d.retryInMs + 999) / 1000), d.errName,
             (unsigned)(d.freeInt / 1024), (unsigned)(d.largestInt / 1024), (unsigned)(d.largestDma / 1024));
  lv_label_set_text(aboutWifi, t);
  lv_obj_set_style_text_color(aboutWifi, C(d.ready ? CYD32_SONAR_G4 : COL_HIT), 0);
}

// Back stack: every screen change pushes the screen it leaves (tabs too);
// KEYA long pops it, KEYB long clears it and goes to SONAR (ui::HOME).
void pushBack(ui::Screen s) {
  if (s == ui::BOOT || s == ui::OTA || s == ui::EVOLUTION || s == ui::BEEP) return;
  if (backN && backStk[backN - 1] == s) return;
  if (backN == (int)(sizeof backStk / sizeof backStk[0])) {
    memmove(backStk, backStk + 1, sizeof backStk - sizeof backStk[0]);
    backN--;
  }
  backStk[backN++] = s;
}
void goBack() {
  if (cur == ui::OTA) { cancelReq = true; return; }  // KEYA long closes the LAN update session
  ui::Screen to = ui::HOME;
  while (backN) {
    to = backStk[--backN];
    if (to != cur) break;
    to = ui::HOME;
  }
  if (to == cur) return;
  navBack = true;
  ui::show(to);
  navBack = false;
}
void goHome() {
  if (cur == ui::OTA) return;
  backN = 0;
  if (cur == ui::HOME) return;
  navBack = true;
  ui::show(ui::HOME);
  navBack = false;
}
// KEYA short: next item on the screen; on a tab screen without items, the next tab.
void goNext() {
  switch (cur) {
    case ui::SONAR: {
      // Pins the next contact clockwise (same as TRACK on the detail view).
      const int i = uic::nextClockwise(sonarEnt, sonarN, sonarSel >= 0 ? sonarEnt[sonarSel].id : 0, sonarSel >= 0);
      if (i >= 0) { trackedId = sonarEnt[i].id; hasTracked = true; refreshSonar(); }
      break;
    }
    case ui::CREATURE: creaFocus = creaFocus ? 0 : 1; paintCreaFocus(); break;
    case ui::MENU: menuSel = (menuSel + 1) % uic::kMenuN; if (menuObj) lv_obj_invalidate(menuObj); break;
    case ui::DETAILS: detailsNext(); break;
    case ui::COUNTERS:  // lists: next row, then the next page after the last row
      if (dashPage > 0 && rowSel + 1 < rowN) { rowSel++; ui::refresh(); }
      else dashStep(1);
      break;
    case ui::EVOLUTION: ui::show(ui::CREATURE); break;
    default: break;  // WARDRIVE, ABOUT, UPDATE_CONFIRM: nothing to step through
  }
}
// KEYB short: select / open the detail of the highlighted item.
void doSelect() {
  switch (cur) {
    case ui::MENU: openMenu(menuSel); break;
    case ui::SONAR:
      if (sonarSel >= 0 && sonarSel < sonarN) { selectEntry(sonarEnt[sonarSel]); ui::show(ui::DETAILS); }
      break;
    case ui::DETAILS: onTrack(nullptr); break;
    case ui::COUNTERS:
      if (dashPage == 0) ui::show(ui::ABOUT);
      else openRow(rowSel);
      break;
    case ui::CREATURE: confirmCrea(); break;
    case ui::EVOLUTION: ui::show(ui::CREATURE); break;
    case ui::ABOUT: goBack(); break;
    default: break;
  }
}

lv_obj_t *presBanner = nullptr, *presSub = nullptr, *presRing = nullptr;
void clearContent() {
  feed::stop();  // its objects live in content
  freeCreature();
  lv_obj_clean(content);
  if (fxTimer) { lv_timer_delete(fxTimer); fxTimer = nullptr; }
  radarObj = bootLogo = bootTitle = scanLine = bootLoad = nullptr;
  hudW = hudB = hudR = hudSel = hudSel2 = hudMode = hudBeep = wdRecDot = attnLbl = modeArc = nullptr;
  detBody = aboutWifi = nullptr;
  otaToken = otaInfo = otaMsg = otaPct = otaConfirm = otaClose = nullptr;
  wdTimerLbl = wdRecLbl = creaImg = creaInfo = flash = menuObj = nullptr;
  petBtn = feedBtn = petLbl = feedLbl = okTag = nullptr;
  if (sonarTimer) { lv_timer_delete(sonarTimer); sonarTimer = nullptr; }
  pageTitle = rowBox = emptyLbl = cntBadge = cntSub = nullptr;
  memset(rowLbl, 0, sizeof rowLbl);
  sonarN = 0;
  memset(bootMsg, 0, sizeof bootMsg);
  presBanner = presSub = presRing = nullptr;
}
void onPresenceBack(lv_event_t *) { goBack(); }
// Node link actions are long holds (presence::holdMs), never a tap.
void onPresHold(lv_event_t *e) {
  static uint32_t t0 = 0;
  static bool fired = false;
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) { t0 = lv_tick_get(); fired = false; return; }
  if (code != LV_EVENT_PRESSING || fired) return;
  const auto g = (presence::Gesture)(intptr_t)lv_event_get_user_data(e);
  if (lv_tick_elaps(t0) < presence::holdMs(g)) return;
  fired = true;
  presence::gesture(g);
}
void holdButton(const char *t, int x, int y, presence::Gesture g, uint16_t col) {
  lv_obj_t *b = button(content, t, x, y, 96, 40, nullptr, nullptr, col);
  lv_obj_add_event_cb(b, onPresHold, LV_EVENT_ALL, (void *)(intptr_t)g);
}
void buildPresence() {
  txt("PRESENCE", &lv_font_montserrat_18, CYD32_SONAR_G4, 78);
  presBanner = label(content, "NOT ENOUGH FRAMES", &lv_font_montserrat_18, CYD32_SONAR_G4);
  lv_obj_set_width(presBanner, 280);
  lv_obj_set_style_text_align(presBanner, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(presBanner, LV_ALIGN_TOP_MID, 0, 118);
  presSub = label(content, "", &lv_font_montserrat_16, CYD32_SONAR_G3);
  lv_obj_align(presSub, LV_ALIGN_TOP_MID, 0, 150);
  txt("2.4 GHz only", &lv_font_montserrat_14, CYD32_SONAR_G3, 178);
  presRing = lv_arc_create(content);
  lv_obj_set_size(presRing, 90, 90);
  lv_obj_align(presRing, LV_ALIGN_TOP_MID, 0, 200);
  lv_arc_set_bg_angles(presRing, 0, 360);
  lv_obj_set_style_arc_width(presRing, 10, LV_PART_MAIN);
  lv_obj_set_style_arc_color(presRing, C(CYD32_SONAR_G2), LV_PART_MAIN);
  lv_obj_remove_style(presRing, nullptr, LV_PART_KNOB);
  lv_obj_remove_style(presRing, nullptr, LV_PART_INDICATOR);
  lv_obj_remove_flag(presRing, LV_OBJ_FLAG_CLICKABLE);
  holdButton("LINK", CX - 150, 300, presence::G_LINK, CYD32_SONAR_G4);
  holdButton("NODE", CX - 48, 300, presence::G_NODE, COL_YEL);
  holdButton("PAIR", CX + 54, 300, presence::G_PAIR, COL_YEL);
  button(content, "BACK", CX - 100, 352, 96, 40, onPresenceBack, nullptr, CYD32_SONAR_G4);
  holdButton("WIPE", CX + 4, 352, presence::G_WIPE, COL_HIT);
  presence::start();
}
void refreshPresence() {
  if (!presBanner) return;
  const presence::View v = presence::poll(nowMs);
  lv_label_set_text(presBanner, presence::bannerFor(v));
  const bool move = v.banner == presence::MOTION;
  lv_obj_set_style_text_color(presBanner, C(move ? CYD32_SONAR_G5 : CYD32_SONAR_G4), 0);
  char s[48];
  presence::subText(v, s, sizeof s);
  lv_label_set_text(presSub, s);
  if (!presRing) return;
  const bool blink = move && ((nowMs / 280) & 1);
  lv_obj_set_style_arc_color(presRing, C(blink ? CYD32_SONAR_G5 : CYD32_SONAR_G2), LV_PART_MAIN);
}
}  // namespace

namespace ui {
void begin() {
  // View buffers: PSRAM, once (RAM only, never freed).
  if (!gSnap) gSnap = (det::Entry *)cyd32_big_alloc(sizeof(det::Entry) * det::kMax);
  if (!sonarEnt) sonarEnt = (det::Entry *)cyd32_big_alloc(sizeof(det::Entry) * kSonarMax);
  if (!sonarRc) sonarRc = (radar::Contact *)cyd32_big_alloc(sizeof(radar::Contact) * kSonarMax);
  if (!wardRc) wardRc = (radar::Contact *)cyd32_big_alloc(sizeof(radar::Contact) * radar::kMaxContacts);
  if (!prioQ) { void *m = cyd32_big_alloc(sizeof(banner::Queue)); if (m) prioQ = new (m) banner::Queue(); }
  buildChrome();
  if (prioQ) prioQ->reset(millis(), false);
  lv_obj_add_event_cb(prioBox, [](lv_event_t *e) {
    lv_event_stop_bubbling(e);
    if (prioQ && prioQ->dismiss(millis())) {
      lv_obj_add_flag(prioBox, LV_OBJ_FLAG_HIDDEN);
      lv_label_set_text(keyAL, cur == ui::CREATURE ? "PET/FEED" : "NEXT");
    }
  }, LV_EVENT_CLICKED, nullptr);
  if (!btnTimer) btnTimer = lv_timer_create(btnTick, 50, nullptr);
  show(BOOT);
}
void show(Screen s) {
  if (cur == PRESENCE && s != PRESENCE) presence::stop();
  if (cur != s && !navBack) pushBack(cur);
  if (s == BEEP) { beep::toggle(); if (menuObj) lv_obj_invalidate(menuObj); return; }  // MENU action
  if (s != DETAILS && s != COUNTERS) rowSel = 0;
  clearContent();
  cur = s;
  phosphor = s == BOOT || s == SONAR || s == WARDRIVING;
  // Curved 4-tab band on every screen (user decision, 18 Nov 2026), except
  // boot and the running LAN update session.
  const bool tabs = s != BOOT && s != OTA;
  setTabs(tabs);
  styleChrome();
  switch (s) {
    case BOOT: buildBoot(); break;
    case SONAR: buildSonar(); break;
    case CREATURE: buildCreature(); break;
    case MENU: buildMenu(); break;
    case DETAILS: buildDetails(); break;
    case WARDRIVING: buildWardriving(); break;
    case UPDATE_CONFIRM: buildUpdateConfirm(); break;
    case OTA: buildOta(); break;
    case ABOUT: buildAbout(); break;
    case COUNTERS: buildCounters(); break;
    case EVOLUTION: buildEvolution(); break;
    case BEEP: break;
    case PRESENCE: buildPresence(); break;
  }
  refresh();
}
void refresh() {
  nowMs = lv_tick_get();
  refreshStatus();
  if (prioQ) {
    det::BannerEvt evs[det::kBannerRing];
    const int n = det::pollBanners(evs, det::kBannerRing);
    for (int i = 0; i < n; i++) {
      if (!prioQ->push(banner::Event{evs[i].id, evs[i].ms, evs[i].kind, evs[i].badges, evs[i].maker})) det::deferBanner(evs[i].id);
    }
    const bool sup = cur == ui::BOOT || cur == ui::UPDATE_CONFIRM || cur == ui::OTA || cur == ui::PRESENCE;
    if (prioQ->tick(millis(), sup, det::isVisible, det::deferBanner) && prioBox) {
      const banner::View &v = prioQ->view();
      if (!v.visible) {
        lv_obj_add_flag(prioBox, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(keyAL, cur == ui::CREATURE ? "PET/FEED" : "NEXT");
      } else {
        lv_obj_set_style_border_color(prioBox, C(v.style == banner::STYLE_DRONE ? COL_DRONE : CYD32_SONAR_G4), 0);
        lv_label_set_text(prioTitle, v.title);
        lv_label_set_text(prioAdvice, v.advice);
        lv_obj_remove_flag(prioBox, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(prioBox);
        raiseOtaBanner();
        lv_label_set_text(keyAL, "CLOSE");
      }
    }
  }
  switch (cur) {
    case SONAR: refreshSonar(); break;
    case CREATURE: refreshCreature(); break;
    case DETAILS: refreshDetails(); break;
    case WARDRIVING: refreshWardriving(); break;
    case OTA: refreshOta(); break;
    case COUNTERS: refreshCounters(); break;
    case ABOUT: refreshAbout(); break;
    case PRESENCE: refreshPresence(); break;
    default: break;
  }
}
bool takeUpdateRequest() { bool r = updateReq; updateReq = false; return r; }
bool pinnedTarget(uint32_t &id) { id = trackedId; return hasTracked; }
bool takeCancelRequest() { bool r = cancelReq; cancelReq = false; return r; }
void setBootProgress(int pct, const char *msg) {
  if (cur != BOOT || !radarObj) return;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  radar::setProgress(radarObj, pct);
  char t[16];
  snprintf(t, sizeof t, "LOAD %d%%", pct);
  if (bootLoad) lv_label_set_text(bootLoad, t);
  // Light BLE / WIFI / RID as the self-test advances ("BLE OK", "WIFI OK", "RID OK").
  const int step = msg && msg[0] == 'W' ? 1 : msg && msg[0] == 'R' ? 2 : msg && msg[0] == 'B' ? 0 : -1;
  static const char *ok[3] = {"BLE OK", "WIFI OK", "RID OK"};
  for (int i = 0; i < 3; i++) {
    if (!bootMsg[i] || i > step) continue;
    lv_label_set_text(bootMsg[i], ok[i]);
    lv_obj_set_style_text_color(bootMsg[i], C(CYD32_SONAR_G4), 0);
  }
}
}
#endif
