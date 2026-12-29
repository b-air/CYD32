// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// 320x170 keyboard UI: SONAR / DASH / CREA / MENU. No GRID, no TORPEDO.
#include "app.hpp"
#include "lvgl.h"
#include "creature_view.hpp"
#include "gps.hpp"
#include "live.hpp"
#include "tone.hpp"
#include "radio.hpp"
#include "Arduino.h"
#include "bearing.h"
#include "creature.h"
#include "cyd32_palette.h"
#include "cyd32_sonar_theme.h"
#include "detections.h"
#include "privacy.h"
#include "prox_beep.h"
#include "rssi_track.h"
#include "signatures.h"
#include "priority_banner.h"
#include "ui_common.h"
#include "ui_feed.h"
#include "ui_radar.h"
#include "lvgl.h"
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#ifndef CYD32_CZ_VERSION
#define CYD32_CZ_VERSION "dev"
#endif
#ifndef CYD32_CZ_COMMIT
#define CYD32_CZ_COMMIT "unknown"
#endif

namespace cz {
const char *lookup_ssid(uint32_t id);
}

namespace czui {
enum Page { PG_SONAR, PG_DASH, PG_CREA, PG_MENU, PG_DETAIL, PG_WARD, PG_ABOUT, PG_UPDATE, PG_PRESENCE };
constexpr int kW = 320, kH = 170, kHead = 16, kAttn = 12, kTabs = 22;
Page page = PG_SONAR, back = PG_SONAR;
enum MenuLv { MN_ROOT, MN_MODE, MN_SRC, MN_SOUND, MN_INFO };
int focus = 0, sonar_i = -1, wifi_src = 0, bt_src = 0;
MenuLv menu_lv = MN_ROOT;
bool beep_on = false, have_pin = false, sim = true, quit = false;
lv_obj_t *help_box = nullptr, *esc_box = nullptr;
lv_obj_t *prio_box = nullptr, *prio_title = nullptr, *prio_esc = nullptr, *prio_advice = nullptr;
banner::Queue prioQ;
uint32_t pin = 0, beep_at = 0, flash_until = 0;
det::Cat mode = det::CAT_ALL;
cz::FilterGesture gesture{};
bool skim_on = false;
uic::View view = uic::V_WIFI;
det::Entry shown{};
bool have_shown = false;
lv_obj_t *scr = nullptr, *header = nullptr, *attn = nullptr, *radar = nullptr, *side = nullptr, *side_id = nullptr;
radar::Style style{};
CzOpts opt;
int frame_n = 0;
bool self_ok = true, dash_ok = false;

lv_color_t C(uint16_t v) { return lv_color_make(((v >> 11) & 0x1f) << 3, ((v >> 5) & 0x3f) << 2, (v & 0x1f) << 3); }
lv_color_t hex(uint32_t v) { return lv_color_hex(v); }

void sim_tick() {
  if (!sim) return;
  const uint32_t t = millis();
  const int8_t rssi = (int8_t)(-78 + (int)((t / 180) % 48));
  const uint8_t ap[6] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x01};
  const uint8_t fl[6] = {0xB4, 0x1E, 0x52, 0x10, 0x00, 0x01};
  const uint8_t ble[6] = {0x02, 0xAA, 0x00, 0x00, 0x10, 0x01};
  const uint8_t dr[6] = {0x02, 0xD0, 0x00, 0x00, 0x00, 0x02};
  det::report(det::WIFI, ap, rssi, 6, det::traitBit(det::AP) | det::traitBit(det::G24) | det::traitBit(det::OPEN), sig::RANDOM_ADDR);
  det::report(det::WIFI, fl, (int8_t)(rssi - 8), 11, det::traitBit(det::AP) | det::traitBit(det::G24), sig::FLOCK);
  det::report(det::BLE, ble, (int8_t)(rssi + 6), 0, det::traitBit(det::TRK), sig::TRK | sig::RANDOM_ADDR);
  det::report(det::DRONE, dr, (int8_t)(rssi - 4), 6, 0, 0);
}

void seed_dash() {
  for (int i = 0; i < 9; i++) {
    const uint8_t mac[6] = {0x02, 0xD4, 0x00, 0x00, 0x10, (uint8_t)(0xA0 + i)};
    det::report(det::WIFI, mac, (int8_t)(-42 - i), 6, det::traitBit(det::AP) | det::traitBit(det::G24), 0);
  }
}

void counts_refresh() {
  sim_tick();
  if (!sim) live_poll();
  const auto c = det::counts();
  creature::update(c.recent3m, c.unique24h, (uint16_t)c.droneEver, c.seenTraits);
}

lv_obj_t *lab(lv_obj_t *p, const char *t, int x, int y, const lv_font_t *f, uint16_t col) {
  lv_obj_t *o = lv_label_create(p);
  lv_label_set_text(o, t);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_style_text_font(o, f, 0);
  lv_obj_set_style_text_color(o, C(col), 0);
  return o;
}

void contact_text(char *head, size_t nh, char *body, size_t nb) {
  snprintf(head, nh, "no contact");
  if (nb) body[0] = 0;
  if (!have_shown) return;
  char id[9], badges[40], band[48];
  privacy::idToStr(shown.id, id);
  uic::badgeStrMaker(shown.badges, shown.maker, badges, sizeof badges, true);
  const char *nm = cz::lookup_ssid(shown.id);
  if (!nm) nm = "";
  const uint16_t mhz = cz::lookup_mhz(shown.id);
  // Split the band at the field boundary so "5620 MHz" stays on its own line.
  if (mhz >= 5925)
    snprintf(band, sizeof band, "6 GHz  ch %u\n%u MHz", shown.channel, mhz);
  else if (mhz >= 5000)
    snprintf(band, sizeof band, "5 GHz  ch %u\n%u MHz", shown.channel, mhz);
  else if (mhz)
    snprintf(band, sizeof band, "2.4 GHz  ch %u\n%u MHz", shown.channel, mhz);
  else
    snprintf(band, sizeof band, "ch %u", shown.channel);
  char conf[32];
  conf[0] = 0;
  if (shown.badges & sig::TRK)
    snprintf(conf, sizeof conf, "TRK %s", cz::conf_word(shown.id, sig::TRK));
  if (shown.badges & sig::FLOCK) {
    char extra[20];
    snprintf(extra, sizeof extra, "%sFLOCK %s", conf[0] ? " " : "", cz::conf_word(shown.id, sig::FLOCK));
    strncat(conf, extra, sizeof conf - strlen(conf) - 1);
  }
  snprintf(head, nh, "%s  %s", id, uic::kindName(shown.kind));
  if (shown.kind == det::DRONE) {
    snprintf(body, nb, "%s%s%d dBm  %s\nRID frame\n%s\nbearing %u",
             nm[0] ? nm : "", nm[0] ? "\n" : "",
             det::smoothed(shown), rssi::zone(det::smoothed(shown)),
             badges[0] ? badges : "-", shown.bearing);
  } else {
    snprintf(body, nb, "%s%s%d dBm  %s\n%s\n%s%s%s\nbearing %u",
             nm[0] ? nm : "", nm[0] ? "\n" : "",
             det::smoothed(shown), rssi::zone(det::smoothed(shown)), band,
             conf[0] ? conf : (badges[0] ? badges : "-"),
             cz::is_skim(shown.id) ? "\n" : "",
             cz::is_skim(shown.id) ? cz::skim_caveat() : "",
             shown.bearing);
  }
}

void refresh_side() {
  if (!side || !side_id) return;
  char head[48], body[256];
  contact_text(head, sizeof head, body, sizeof body);
  lv_label_set_text(side_id, head);
  lv_obj_set_style_text_color(side_id, C(have_shown ? CYD32_COL_CYAN : CYD32_COL_WHITE), 0);
  lv_label_set_text(side, body);
}

void paint_sonar();
void refresh_side();
void refresh_attn();
void open_page(Page p);
void show(Page p);
int snap(det::Entry *out, int max, det::Cat cat) {
  det::Entry tmp[96];
  const int n = det::snapshot(tmp, 96, cat);
  int w = 0;
  for (int i = 0; i < n && w < max; i++) {
    if (cat == det::CAT_WIFI && cz::is_probe(tmp[i].id)) continue;
    out[w++] = tmp[i];
  }
  return w;
}
const char *mode_label(det::Cat c) {
  switch (c) {
    case det::CAT_ALL: return "ALL";
    case det::CAT_WIFI: return "WIFI";
    case det::CAT_BLE: return "BT";
    case det::CAT_FLOCK: return "FLOCK";
    case det::CAT_RID: return "DRONE";
    default: return det::catName(c);
  }
}
void apply_filter(int dir) {
  cz::filter_press(gesture, dir, millis());
  mode = gesture.mode;
  det::setSonarCat(mode);
  if (gesture.ext == 3) {
    skim_on = true;
    if (page == PG_DASH) open_page(PG_DASH);
    else show(PG_DASH);
    return;
  }
  skim_on = false;
  if (gesture.ext > 0) {
    if (page != PG_SONAR) show(PG_SONAR);
    else { paint_sonar(); refresh_side(); refresh_attn(); }
    return;
  }
  if (page == PG_SONAR) { paint_sonar(); refresh_side(); refresh_attn(); }
  else if (page == PG_MENU) open_page(PG_MENU);
}
int menu_count() {
  if (menu_lv == MN_ROOT) return 6;
  if (menu_lv == MN_MODE) return 5;
  if (menu_lv == MN_SRC) return 3;
  if (menu_lv == MN_SOUND) return 2;
  if (menu_lv == MN_INFO) return 7;
  return 6;
}
bool help_known() {
  const char *home = getenv("HOME");
  if (!home || !*home) return false;
  char path[512];
  snprintf(path, sizeof path, "%s/.config/cyd32/help-seen", home);
  return access(path, F_OK) == 0;
}
void help_mark() {
  const char *home = getenv("HOME");
  if (!home || !*home) return;
  char dir[512];
  snprintf(dir, sizeof dir, "%s/.config", home);
  mkdir(dir, 0755);
  snprintf(dir, sizeof dir, "%s/.config/cyd32", home);
  mkdir(dir, 0755);
  snprintf(dir, sizeof dir, "%s/.config/cyd32/help-seen", home);
  const int fd = open(dir, O_CREAT | O_WRONLY, 0644);
  if (fd >= 0) close(fd);
}
void dismiss_help() {
  if (help_box) { lv_obj_delete(help_box); help_box = nullptr; }
  help_mark();
}
void sync_prio_ui() {
  if (!prio_box) return;
  const banner::View &v = prioQ.view();
  if (!v.visible) {
    lv_obj_add_flag(prio_box, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_set_style_border_color(prio_box, C(v.style == banner::STYLE_DRONE ? CYD32_COL_DRONE : CYD32_SONAR_G4), 0);
  lv_label_set_text(prio_title, v.title);
  lv_label_set_text(prio_advice, v.advice);
  lv_obj_remove_flag(prio_box, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(prio_box);
}

void build_prio_box(lv_obj_t *s) {
  prio_box = lv_obj_create(s);
  lv_obj_remove_style_all(prio_box);
  lv_obj_set_pos(prio_box, 4, 16);
  lv_obj_set_size(prio_box, 312, 34);
  lv_obj_set_style_bg_color(prio_box, C(CYD32_SONAR_G1), 0);
  lv_obj_set_style_bg_opa(prio_box, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(prio_box, C(CYD32_SONAR_G4), 0);
  lv_obj_set_style_border_width(prio_box, 1, 0);
  lv_obj_remove_flag(prio_box, LV_OBJ_FLAG_SCROLLABLE);
  prio_title = lab(prio_box, "", 6, 3, &lv_font_montserrat_12, CYD32_COL_WHITE);
  lv_obj_set_width(prio_title, 268);
  lv_label_set_long_mode(prio_title, LV_LABEL_LONG_CLIP);
  prio_esc = lab(prio_box, "ESC", 280, 5, &lv_font_unscii_8, CYD32_SONAR_G4);
  prio_advice = lab(prio_box, "", 6, 21, &lv_font_unscii_8, CYD32_SONAR_G4);
  lv_obj_set_width(prio_advice, 300);
  lv_label_set_long_mode(prio_advice, LV_LABEL_LONG_CLIP);
  lv_obj_add_flag(prio_box, LV_OBJ_FLAG_HIDDEN);
}

void refresh_prio() {
  det::BannerEvt evs[det::kBannerRing];
  const int n = det::pollBanners(evs, det::kBannerRing);
  for (int i = 0; i < n; i++) {
    if (!prioQ.push(banner::Event{evs[i].id, evs[i].ms, evs[i].kind, evs[i].badges, evs[i].maker})) det::deferBanner(evs[i].id);
  }
  const bool sup = page == PG_PRESENCE || help_box != nullptr || esc_box != nullptr;
  if (prioQ.tick(millis(), sup, det::isVisible, det::deferBanner)) sync_prio_ui();
}

void show_esc_hint() {
  if (prioQ.visible()) {
    prioQ.dismiss(millis(), true);
    sync_prio_ui();
    return;
  }
  if (!scr || esc_box) return;
  esc_box = lv_obj_create(scr);
  lv_obj_set_pos(esc_box, 36, 68);
  lv_obj_set_size(esc_box, 248, 32);
  lv_obj_set_style_bg_color(esc_box, hex(0x04140c), 0);
  lv_obj_set_style_bg_opa(esc_box, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(esc_box, C(CYD32_COL_AMBER), 0);
  lv_obj_set_style_border_width(esc_box, 1, 0);
  lv_obj_set_style_pad_all(esc_box, 4, 0);
  lv_obj_remove_flag(esc_box, LV_OBJ_FLAG_SCROLLABLE);
  lab(esc_box, "Hold ESC to quit", 48, 8, &lv_font_unscii_8, CYD32_COL_WHITE);
}
void show_help() {
  if (!scr || help_box) return;
  help_box = lv_obj_create(scr);
  lv_obj_set_pos(help_box, 8, 20);
  lv_obj_set_size(help_box, 304, 128);
  lv_obj_set_style_bg_color(help_box, hex(0x04140c), 0);
  lv_obj_set_style_bg_opa(help_box, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(help_box, C(CYD32_COL_AMBER), 0);
  lv_obj_set_style_border_width(help_box, 1, 0);
  lv_obj_set_style_pad_all(help_box, 4, 0);
  lv_obj_remove_flag(help_box, LV_OBJ_FLAG_SCROLLABLE);
  lab(help_box,
      "F X   up down\n"
      "Z C   back select\n"
      "Fn+F/X/Z/C  same\n"
      "Enter select\n"
      "4 sonar   5 dash\n"
      "6 crea    7 menu\n"
      "8 mode    Q quit\n"
      "8x2 TRK META SKIM",
      6, 4, &lv_font_unscii_8, CYD32_COL_WHITE);
}
void header_text() {
  if (!header) return;
  char b[96];
  const char *radio = sim ? "SIM" : live_header_radio();
  const char *who = page == PG_PRESENCE ? "PRESENCE" : page == PG_DASH && skim_on ? "SKIM"
                    : page == PG_SONAR ? mode_label(mode) : page == PG_DASH ? uic::kViewTxt[view]
                    : page == PG_MENU ? "MENU" : "CYD32";
  const bool flash = beep_on && (int32_t)(millis() - flash_until) < 0;
  snprintf(b, sizeof b, "%s%s%s %s", who, flash ? "*" : "", beep_on ? "" : " mute", radio);
  lv_label_set_text(header, b);
}

void beep_poll() {
  if (!beep_on) return;
  det::Entry ents[96];
  const int n = snap(ents, 96, mode);
  bool found = false;
  int best = -128;
  if (have_pin) {
    for (int i = 0; i < n; i++) {
      if (ents[i].id != pin) continue;
      if (cz::is_skim(ents[i].id)) return;
      best = det::smoothed(ents[i]);
      found = true;
      break;
    }
  }
  if (!found) {
    for (int i = 0; i < n; i++) {
      const det::Entry &e = ents[i];
      if (cz::is_skim(e.id) || e.kind == det::DRONE) continue;
      if (cz::low_conf(e.id, e.badges)) continue;
      const int sm = det::smoothed(e);
      if (!found || sm > best) { best = sm; found = true; }
    }
  }
  if (!found) return;
  const int8_t dbm = (int8_t)best;
  const uint32_t iv = beep_rules::intervalMs(dbm);
  if (!iv) return;
  const uint32_t now = millis();
  if ((int32_t)(now - beep_at) >= 0) {
    flash_until = now + beep_rules::kToneMs;
    beep_at = now + iv;
    if (!sim) tone_beep();
  }
}

void style_scope() {
  memset(&style, 0, sizeof style);
  // Oval scope under the attention line: 184x120, centre (92,58), rx 88, ry 54.
  style.cx = 92; style.cy = 58; style.rim = 88;
  style.rx = 88; style.ry = 54;
  style.rings[0] = 18; style.rings[1] = 36; style.rings[2] = 52;
  style.bg = CYD32_SONAR_BG_CYD;
  style.ringCol = CYD32_SONAR_G2;
  style.wedge = cyd32_sonar_wedge_cyd;
  style.droneRamp = cyd32_sonar_drone_decay_cyd;
  style.rimW = 1; style.tick5 = 2; style.tick10 = 3; style.tick30 = 4;
  style.skip0 = 1; style.skip1 = 0; style.crossR = 4;
  style.idFont = &lv_font_unscii_8;
  style.echoR = 2; style.boxSize = 11; style.boxW = 1; style.lineW = 1; style.underW = 1;
  style.sweep = true;
}

int prev_clockwise(const det::Entry *e, int n, uint32_t cur, bool have) {
  if (n <= 0) return -1;
  int cur_key = -1;
  if (have) for (int i = 0; i < n; i++) if (e[i].id == cur) { cur_key = e[i].bearing * 1000 + (int)(e[i].id % 1000); break; }
  int best = -1, best_key = -1, last = 0, last_key = -1;
  for (int i = 0; i < n; i++) {
    const int key = e[i].bearing * 1000 + (int)(e[i].id % 1000);
    if (key > last_key) { last_key = key; last = i; }
    if (cur_key >= 0 && key < cur_key && key > best_key) { best_key = key; best = i; }
  }
  return best >= 0 ? best : last;
}

void refresh_attn() {
  if (!attn) return;
  det::Entry ents[96];
  const int n = det::snapshot(ents, 96, det::CAT_ALL);
  char line[64];
  const bool notable = cz::attention_line(line, sizeof line, ents, n);
  lv_label_set_text(attn, line);
  const bool pulse = notable && ((millis() / 350u) % 2u) == 0;
  lv_obj_set_style_text_color(attn, C(notable ? (pulse ? CYD32_COL_AMBER : CYD32_COL_WHITE) : CYD32_SONAR_G3), 0);
}

void paint_sonar() {
  det::Entry ents[32];
  const int n = snap(ents, 32, mode);
  if (sonar_i >= n) sonar_i = n - 1;
  if (sonar_i < 0 && n > 0) sonar_i = 0;
  radar::Contact cs[32];
  const uint32_t now = millis();
  for (int i = 0; i < n; i++) {
    uic::toContact(style, ents[i], now, cs[i]);
    uic::tag2(ents[i].id, cs[i].id);
  }
  if (radar) radar::setContacts(radar, cs, n, sonar_i);
  have_shown = sonar_i >= 0 && sonar_i < n;
  if (have_shown) shown = ents[sonar_i];
}

void add_tabs(lv_obj_t *s) {
  const char *t[4] = {"SONAR", "DASH", "CREA", "MENU"};
  const Page pg[4] = {PG_SONAR, PG_DASH, PG_CREA, PG_MENU};
  // Keys 4–8 of the top row. Published hint boxes are 22px at x = 49, 105, 161, 217, 273.
  // The four tabs sit on the centres of the first four of those keys.
  const int cx[4] = {60, 116, 172, 228};
  for (int i = 0; i < 4; i++) {
    const int w = (int)strlen(t[i]) * 8;
    lab(s, t[i], cx[i] - w / 2, kH - 14, &lv_font_unscii_8, page == pg[i] ? CYD32_COL_AMBER : CYD32_COL_CYAN);
  }
}

void open_page(Page p);

void fill_body(lv_obj_t *s) {
  const int y0 = kHead + 2;
  if (page == PG_SONAR) {
    attn = lab(s, "nothing notable", 4, kHead, &lv_font_unscii_8, CYD32_SONAR_G3);
    radar = radar::create(s, 0, kHead + kAttn, 184, kH - kHead - kAttn - kTabs, style);
    paint_sonar();
    refresh_attn();
    char head[48], body[256];
    contact_text(head, sizeof head, body, sizeof body);
    const int yside = kHead + kAttn + 2;
    side_id = lab(s, head, 188, yside, &lv_font_montserrat_12, have_shown ? CYD32_COL_CYAN : CYD32_COL_WHITE);
    lv_obj_set_width(side_id, kW - 188 - 4);
    side = lab(s, body, 188, yside + 15, &lv_font_montserrat_12, CYD32_COL_WHITE);
    lv_obj_set_width(side, kW - 188 - 4);
    lv_label_set_long_mode(side, LV_LABEL_LONG_WRAP);
    return;
  }
  if (page == PG_DASH && skim_on) {
    lab(s, cz::skim_caveat(), 4, y0, &lv_font_unscii_8, CYD32_COL_AMBER);
    cz::SkimRow rows[6];
    const int n = cz::skim_snapshot(rows, 6);
    for (int i = 0; i < n; i++) {
      char id[5], line[48];
      uic::tag4(rows[i].id, id);
      snprintf(line, sizeof line, "%s %s %s", focus == i ? ">" : " ", id, rows[i].why);
      lab(s, line, 4, 36 + i * 14, &lv_font_unscii_8, CYD32_COL_WHITE);
    }
    if (n == 0) lab(s, "nothing visible", 4, 36, &lv_font_montserrat_12, CYD32_SONAR_G3);
    return;
  }
  if (page == PG_DASH) {
    const auto c = det::counts();
    char sum[96];
    snprintf(sum, sizeof sum, "W %u B %u R %u  TRK %u META %u FLK %u\n3 min %u   24 h %u", c.wifi, c.ble, c.drone, c.trk, c.meta, c.flock, c.recent3m, c.unique24h);
    lab(s, sum, 4, y0, &lv_font_unscii_8, CYD32_COL_WHITE);
    det::Entry ents[8];
    det::LogEvt logs[8];
    int n = 0;
    if (view == uic::V_LOG) n = det::logSnapshot(logs, 6);
    else n = snap(ents, 8, view == uic::V_WIFI ? det::CAT_WIFI : view == uic::V_BLE ? det::CAT_BLE : view == uic::V_RID ? det::CAT_RID : det::CAT_ALL);
    int row = 0;
    if (view == uic::V_TAGGED) {
      det::Entry all[96];
      const int m = det::snapshot(all, 96, det::CAT_ALL);
      n = 0;
      for (int i = 0; i < m && n < 8; i++) if (det::isTagged(all[i])) ents[n++] = all[i];
    }
    if (view == uic::V_LOG) {
      for (int i = 0; i < n && row < 6; i++, row++) {
        char id[5], mm[8], line[48];
        uic::tag4(logs[i].id, id);
        uic::mmss(logs[i].ms, mm);
        snprintf(line, sizeof line, "%s %s %s %d", focus == row ? ">" : " ", mm, id, logs[i].rssi);
        lab(s, line, 4, 36 + row * 14, &lv_font_unscii_8, CYD32_COL_WHITE);
      }
    } else {
      for (int i = 0; i < n && row < 6; i++, row++) {
        char id[5], badges[24], line[64];
        uic::tag4(ents[i].id, id);
        uic::badgeStrMaker(ents[i].badges, ents[i].maker, badges, sizeof badges, true);
        snprintf(line, sizeof line, "%s %s %d", focus == row ? ">" : " ", id, det::smoothed(ents[i]));
        if (badges[0]) { strncat(line, " ", sizeof line - strlen(line) - 1); strncat(line, badges, sizeof line - strlen(line) - 1); }
        lab(s, line, 4, 36 + row * 14, &lv_font_unscii_8, ents[i].kind == det::DRONE ? CYD32_COL_AMBER : CYD32_COL_WHITE);
        if (focus == row) { shown = ents[i]; have_shown = true; }
      }
    }
    if (n == 0) lab(s, "nothing visible", 4, 36, &lv_font_montserrat_12, CYD32_SONAR_G3);
    lab(s, focus == n ? "> ABOUT" : "  ABOUT", 4, 36 + 6 * 14, &lv_font_unscii_8, CYD32_COL_CYAN);
    return;
  }
  if (page == PG_MENU) {
    const GpsView gps = gps_view();
    const char *wifi = wifi_src == 1 ? "dongle" : wifi_src == 2 ? "builtin" : "auto";
    const char *bt = bt_src == 1 ? "usb" : bt_src == 2 ? "builtin" : "auto";
    for (int i = 0; i < menu_count(); i++) {
      char line[64];
      const bool cur_mode = menu_lv == MN_MODE && i < 5 && cz::kShortCat[i] == mode;
      if (menu_lv == MN_ROOT) {
        const char *name = i == 0 ? "Sonar mode" : i == 1 ? "Sources" : i == 2 ? "Sound" : i == 3 ? "Info" : i == 4 ? "Presence" : "Back";
        snprintf(line, sizeof line, "%s %s", focus == i ? ">" : " ", name);
      } else if (menu_lv == MN_MODE) {
        snprintf(line, sizeof line, "%s %s%s", focus == i ? ">" : " ", mode_label(cz::kShortCat[i]), cur_mode ? " *" : "");
      } else if (menu_lv == MN_SRC) {
        if (i == 0) snprintf(line, sizeof line, "%s WIFI %s", focus == i ? ">" : " ", wifi);
        else if (i == 1) snprintf(line, sizeof line, "%s BT %s", focus == i ? ">" : " ", bt);
        else snprintf(line, sizeof line, "%s GPS %s", focus == i ? ">" : " ", gps.code);
      } else if (menu_lv == MN_SOUND) {
        const bool on = i == 0;
        snprintf(line, sizeof line, "%s %s%s", focus == i ? ">" : " ", on ? "On" : "Mute", (on == beep_on) ? " *" : "");
      } else {
        if (i == 0) snprintf(line, sizeof line, "%s %s", focus == i ? ">" : " ", CYD32_CZ_VERSION);
        else if (i == 1) snprintf(line, sizeof line, "%s %s", focus == i ? ">" : " ", sim ? "radio SIM" : live_status());
        else if (i == 2) snprintf(line, sizeof line, "%s %s", focus == i ? ">" : " ", sim ? "audio sim" : tone_status());
        else if (i == 3) snprintf(line, sizeof line, "%s GPS %s", focus == i ? ">" : " ", gps.code);
        else if (i == 4) snprintf(line, sizeof line, "%s Keys", focus == i ? ">" : " ");
        else if (i == 5) snprintf(line, sizeof line, "%s Wardrive", focus == i ? ">" : " ");
        else snprintf(line, sizeof line, "%s Update", focus == i ? ">" : " ");
      }
      lab(s, line, 4, y0 + i * 16, &lv_font_unscii_8, focus == i ? CYD32_COL_AMBER : CYD32_COL_WHITE);
    }
    return;
  }
  if (page == PG_DETAIL && have_shown) {
    char id[9], badges[40], b[160];
    privacy::idToStr(shown.id, id);
    uic::badgeStrMaker(shown.badges, shown.maker, badges, sizeof badges, true);
    const uint16_t mhz = cz::lookup_mhz(shown.id);
    char conf[32];
    conf[0] = 0;
    if (shown.badges & sig::TRK) snprintf(conf, sizeof conf, "TRK %s", cz::conf_word(shown.id, sig::TRK));
    if (shown.badges & sig::FLOCK) {
      char extra[20];
      snprintf(extra, sizeof extra, "%sFLOCK %s", conf[0] ? " " : "", cz::conf_word(shown.id, sig::FLOCK));
      strncat(conf, extra, sizeof conf - strlen(conf) - 1);
    }
    snprintf(b, sizeof b, "%s  %s\n%d dBm  %s\n%s%u%s\n%s\n%s%s\nbearing %u  indicative\n%s",
             id, uic::kindName(shown.kind), det::smoothed(shown), rssi::zone(det::smoothed(shown)),
             mhz >= 5925 ? "6 GHz " : mhz >= 5000 ? "5 GHz " : mhz ? "2.4 GHz " : "ch ",
             mhz ? (unsigned)mhz : shown.channel, mhz ? " MHz" : "",
             shown.kind == det::DRONE ? "RID frame" : (conf[0] ? conf : (badges[0] ? badges : "-")),
             cz::is_skim(shown.id) ? cz::skim_caveat() : "",
             cz::is_skim(shown.id) ? "\n" : "",
             shown.bearing, have_pin && pin == shown.id ? "TRACK" : "enter = track");
    lab(s, b, 8, y0, &lv_font_montserrat_12, CYD32_COL_WHITE);
    return;
  }
  if (page == PG_WARD) {
    lab(s, "RAM log only. microSD is the system disk.", 4, y0, &lv_font_unscii_8, CYD32_COL_AMBER);
    det::LogEvt logs[6];
    const int n = det::logSnapshot(logs, 6);
    for (int i = 0; i < n; i++) {
      char id[5], mm[8], line[40];
      uic::tag4(logs[i].id, id);
      uic::mmss(logs[i].ms, mm);
      snprintf(line, sizeof line, "%s %s %s", mm, uic::kindName(logs[i].kind), id);
      lab(s, line, 4, 28 + i * 14, &lv_font_unscii_8, CYD32_COL_WHITE);
    }
    if (!n) lab(s, "empty", 4, 28, &lv_font_montserrat_12, CYD32_SONAR_G3);
    return;
  }
  if (page == PG_ABOUT) {
    char b[320];
    const GpsView gps = gps_view();
    snprintf(b, sizeof b, "CYD32 %s\n%s\nAGPL-3.0-only\ngithub.com/b-air/CYD32\n%s\nwifi %s  bt %s\ngps %s  NMEA 9600\nbuilt-in Wi-Fi stays managed\nRX only, no probe, no connect\nQ returns to the carousel",
             CYD32_CZ_VERSION, CYD32_CZ_COMMIT, sim ? "radio SIM" : live_status(),
             sim ? "sim" : live_wifi_src(), sim ? "sim" : live_bt_src(), gps.code);
    lab(s, b, 6, y0, &lv_font_unscii_8, CYD32_COL_WHITE);
    return;
  }
  if (page == PG_UPDATE) {
    lab(s, "Linux update, later.", 8, 40, &lv_font_montserrat_14, CYD32_COL_AMBER);
    lab(s, "No ESP32 OTA on this board.", 8, 64, &lv_font_montserrat_12, CYD32_COL_WHITE);
    return;
  }
  if (page == PG_PRESENCE) {
    lab(s, "PRESENCE", 8, 36, &lv_font_montserrat_14, CYD32_COL_AMBER);
    lab(s, "UNAVAILABLE", 8, 64, &lv_font_montserrat_14, CYD32_COL_WHITE);
    return;
  }
  if (page == PG_CREA) crea_open(s);
}

void open_page(Page p) {
  const bool keep_help = help_box != nullptr;
  help_box = nullptr;
  esc_box = nullptr;
  prio_box = nullptr;
  prio_title = nullptr;
  prio_esc = nullptr;
  prio_advice = nullptr;
  if (page == PG_CREA) crea_close();
  feed::stop();
  if (p != page) focus = 0;
  page = p;
  side = nullptr;
  side_id = nullptr;
  attn = nullptr;
  lv_obj_t *old = scr;
  scr = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(scr, hex(CYD32_SONAR_BG_CYD_HEX), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  header = lab(scr, "", 4, 0, &lv_font_unscii_8, CYD32_SONAR_G4);
  radar = nullptr;
  fill_body(scr);
  add_tabs(scr);
  build_prio_box(scr);
  sync_prio_ui();
  header_text();
  lv_screen_load(scr);
  if (old) lv_obj_delete(old);
  if (keep_help) show_help();
}

void move_sonar(int dir) {
  det::Entry ents[32];
  const int n = snap(ents, 32, mode);
  if (n <= 0) { sonar_i = -1; have_shown = false; return; }
  const uint32_t cur = sonar_i >= 0 && sonar_i < n ? ents[sonar_i].id : 0;
  const int idx = dir > 0 ? uic::nextClockwise(ents, n, cur, sonar_i >= 0) : prev_clockwise(ents, n, cur, sonar_i >= 0);
  sonar_i = idx;
  if (idx >= 0) { pin = ents[idx].id; have_pin = true; }
}

void on_select() {
  if (page == PG_SONAR) {
    if (have_shown) { back = PG_SONAR; open_page(PG_DETAIL); }
    return;
  }
  if (page == PG_DASH) {
    det::Entry ents[8];
    int n = 0;
    if (skim_on) {
      cz::SkimRow rows[8];
      const int ns = cz::skim_snapshot(rows, 8);
      if (focus < ns) {
        det::Entry all[96];
        const int m = det::snapshot(all, 96, det::CAT_ALL);
        for (int i = 0; i < m; i++) if (all[i].id == rows[focus].id) {
          shown = all[i]; have_shown = true; back = PG_DASH; open_page(PG_DETAIL); return;
        }
      }
      return;
    }
    if (view != uic::V_LOG && view != uic::V_TAGGED) {
      const det::Cat c = view == uic::V_WIFI ? det::CAT_WIFI : view == uic::V_BLE ? det::CAT_BLE : view == uic::V_RID ? det::CAT_RID : det::CAT_ALL;
      n = snap(ents, 8, c);
    } else if (view == uic::V_TAGGED) {
      det::Entry all[96];
      const int m = det::snapshot(all, 96, det::CAT_ALL);
      for (int i = 0; i < m && n < 8; i++) if (det::isTagged(all[i])) ents[n++] = all[i];
    }
    if (view != uic::V_LOG && focus < n) { shown = ents[focus]; have_shown = true; back = PG_DASH; open_page(PG_DETAIL); return; }
    if (focus >= n) { back = PG_DASH; open_page(PG_ABOUT); }
    return;
  }
  if (page == PG_MENU) {
    if (menu_lv == MN_ROOT) {
      if (focus == 0) { menu_lv = MN_MODE; focus = 0; }
      else if (focus == 1) { menu_lv = MN_SRC; focus = 0; }
      else if (focus == 2) { menu_lv = MN_SOUND; focus = 0; }
      else if (focus == 3) { menu_lv = MN_INFO; focus = 0; }
      else if (focus == 4) { back = PG_MENU; open_page(PG_PRESENCE); return; }
      else { open_page(PG_SONAR); return; }
      open_page(PG_MENU);
      return;
    }
    if (menu_lv == MN_MODE && focus >= 0 && focus < 5) {
      mode = cz::kShortCat[focus];
      gesture.mode = mode;
      gesture.ext = 0;
      skim_on = false;
      det::setSonarCat(mode);
      open_page(PG_MENU);
      return;
    }
    if (menu_lv == MN_SRC) {
      if (focus == 0) { wifi_src = (wifi_src + 1) % 3; if (!sim) live_set_wifi_src(wifi_src); }
      else if (focus == 1) { bt_src = (bt_src + 1) % 3; if (!sim) live_set_bt_src(bt_src); }
      open_page(PG_MENU);
      return;
    }
    if (menu_lv == MN_SOUND) {
      beep_on = focus == 0;
      open_page(PG_MENU);
      return;
    }
    if (menu_lv == MN_INFO) {
      if (focus == 4) { open_page(PG_MENU); show_help(); return; }
      if (focus == 5) { back = PG_MENU; open_page(PG_WARD); return; }
      if (focus == 6) { back = PG_MENU; open_page(PG_UPDATE); return; }
    }
    return;
  }
  if (page == PG_DETAIL && have_shown) { have_pin = true; pin = shown.id; open_page(PG_DETAIL); }
  if (page == PG_CREA) crea_select();
}

void show(Page p) { if (page != p) open_page(p); }

void menu_back() {
  if (page != PG_MENU || menu_lv == MN_ROOT) { show(PG_SONAR); return; }
  menu_lv = MN_ROOT;
  focus = 0;
  open_page(PG_MENU);
}
void on_act(int act) {
  if (help_box) dismiss_help();
  if (act == CZ_QUIT) { quit = true; return; }
  if (act == CZ_BEEP) { beep_on = !beep_on; if (page == PG_MENU && menu_lv == MN_SOUND) open_page(PG_MENU); return; }
  if (act == CZ_HOME || act == CZ_TAB1) { menu_lv = MN_ROOT; focus = 0; show(PG_SONAR); return; }
  if (act == CZ_TAB2) { skim_on = false; if (gesture.ext == 3) gesture.ext = 0; show(PG_DASH); return; }
  if (act == CZ_TAB3) { show(PG_CREA); return; }
  if (act == CZ_TAB4) {
    menu_lv = MN_ROOT;
    focus = 0;
    if (page == PG_MENU) open_page(PG_MENU);
    else show(PG_MENU);
    return;
  }
  if (act == CZ_ABOUT) { menu_lv = MN_INFO; focus = 0; back = page; open_page(PG_MENU); return; }
  if (act == CZ_BACK) { menu_back(); return; }
  if (act == CZ_MODE_NEXT || act == CZ_MODE_PREV) { apply_filter(act == CZ_MODE_NEXT ? 1 : -1); return; }
  if (act == CZ_PREV || act == CZ_NEXT) {
    const int dir = act == CZ_NEXT ? 1 : -1;
    if (page == PG_SONAR) { move_sonar(dir); paint_sonar(); refresh_side(); refresh_attn(); return; }
    if (page == PG_CREA) { crea_focus(dir); return; }
    if (page == PG_MENU) { focus = (focus + dir + menu_count()) % menu_count(); open_page(PG_MENU); return; }
    if (page == PG_DASH) {
      focus += dir;
      if (focus < 0) focus = 0;
      if (focus > 6) focus = 6;
      open_page(PG_DASH);
      return;
    }
    return;
  }
  if (act == CZ_SELECT) on_select();
}

int run_ui(const CzOpts &o) {
  opt = o;
  sim = o.sim;
  privacy::begin();
  det::begin();
  creature::begin();
  det::setSonarCat(det::CAT_ALL);
  if (o.self_test) seed_dash();
  if (!sim) {
    std::string helper = o.helper ? o.helper : "";
    if (helper.empty() && access("/usr/share/APPLaunch/bin/cyd32-awus-helper", X_OK) == 0)
      helper = "/usr/share/APPLaunch/bin/cyd32-awus-helper";
    if (helper.empty()) {
      char exe[4096];
      const ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
      if (n > 0) {
        exe[n] = 0;
        std::string p(exe);
        const auto slash = p.rfind('/');
        if (slash != std::string::npos) helper = p.substr(0, slash + 1) + "cyd32-awus-helper";
      }
    }
    std::string err = helper.empty() ? "helper missing" : "";
    if (helper.empty() || !live_start(helper, o.sysfs ? o.sysfs : "/sys", err)) live_set_status(err);
  }
  prioQ.reset(millis(), true);
  style_scope();
  open_page(PG_SONAR);
  if (!o.self_test && !help_known()) show_help();
  header_text();
  if (page == PG_SONAR) paint_sonar();
  lv_timer_handler();
  if (!sim) tone_init();
  const int limit = o.frames > 0 ? o.frames : (o.self_test ? 40 : 0);
  while (!quit && (limit == 0 || frame_n < limit)) {
    counts_refresh();
    refresh_prio();
    beep_poll();
    header_text();
    if (page == PG_SONAR) { paint_sonar(); refresh_side(); refresh_attn(); }
    if (o.self_test) {
      if (frame_n == 12) on_act(CZ_TAB3);
      else if (frame_n == 22) {
        on_act(CZ_TAB2);
        if (page == PG_DASH) dash_ok = true;
      } else if (frame_n == 30) on_act(CZ_TAB4);
    }
    lv_timer_handler();
    usleep(5000);
    frame_n++;
  }
  if (page == PG_CREA) crea_close();
  if (!sim) live_stop();
  if (o.self_test) {
    const auto c = det::counts();
    self_ok = dash_ok && c.wifi >= 9 && c.ble >= 1 && c.drone >= 1 && creature::hatched();
    fprintf(stderr, "self-test %s wifi=%u ble=%u drone=%u hatched=%d dash9=%d\n", self_ok ? "OK" : "FAIL",
            c.wifi, c.ble, c.drone, creature::hatched() ? 1 : 0, dash_ok ? 1 : 0);
    return self_ok ? 0 : 1;
  }
  return 0;
}
}  // namespace czui

void cz_act(int act) { czui::on_act(act); }
void cz_esc_hint() { czui::show_esc_hint(); }
int cz_app(const CzOpts &o) { return czui::run_ui(o); }
