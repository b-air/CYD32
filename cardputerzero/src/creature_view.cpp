// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// I4 playback for the shared creature sprites. The frame format matches
// src/ui.cpp. The sprite fills the left column. White text and the stacked
// PET / FEED keys sit on the right. Trait overlays are not drawn.
#include "creature_view.hpp"
#include "cyd32_palette.h"
#include "creature.h"
#include "ui_common.h"
#include "ui_feed.h"
#include "lvgl.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
namespace {
constexpr int kSpr = 64;
constexpr size_t kI4 = kSpr * kSpr / 2;
constexpr size_t kRgb = kSpr * kSpr * 3;
// Zooms unchanged. Size 4 is about 107 px in the left column (x 0..149).
const uint16_t kZoom[4] = {300, 344, 384, 428};
constexpr int kPivotX = 74, kPivotY = 146;
constexpr int kRightX = 156, kRightW = 160;
uint8_t *pool, *i4, *draw, *rgb;
lv_obj_t *img, *name_l, *stats_l, *tr0, *tr1, *toast, *parent;
lv_image_dsc_t dsc;
lv_timer_t *tmr;
const cyd32_anim_t *anim = nullptr;
uint16_t frame = 0;
bool happy = false, hatching = false, egg = false, react = false;
int focus = 0;
uint32_t toast_until = 0, egg_until = 0;
struct Row {
  lv_obj_t *box = nullptr, *chev = nullptr, *name = nullptr;
  lv_obj_t *cap = nullptr, *key = nullptr, *arr = nullptr, *okcap = nullptr, *ok = nullptr;
};
Row pet_row, feed_row;

lv_color_t C(uint16_t v) { return lv_color_make(((v >> 11) & 0x1f) << 3, ((v >> 5) & 0x3f) << 2, (v & 0x1f) << 3); }

void roll(uint8_t *buf, int8_t dx, int8_t dy) {
  if (dy) {
    uint8_t *tmp = rgb;
    memcpy(tmp, buf, kI4);
    for (int y = 0; y < kSpr; y++) memcpy(buf + y * 32, tmp + ((y - dy) & (kSpr - 1)) * 32, 32);
  }
  if (!dx) return;
  for (int y = 0; y < kSpr; y++) {
    uint8_t *row = buf + y * 32, pix[kSpr], out[kSpr];
    for (int x = 0; x < kSpr; x++) { const uint8_t b = row[x / 2]; pix[x] = (x & 1) ? (b & 0x0f) : (b >> 4); }
    for (int x = 0; x < kSpr; x++) out[x] = pix[(x - dx) & (kSpr - 1)];
    for (int x = 0; x < kSpr; x += 2) row[x / 2] = (uint8_t)((out[x] << 4) | out[x + 1]);
  }
}
void blit(uint8_t *dst, int x, int y, int w, int h, const uint8_t *packed) {
  const int sw = (w + 1) / 2;
  for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
    uint8_t v = packed[j * sw + i / 2];
    v = (i & 1) ? (v & 0x0f) : (v >> 4);
    const int X = x + i, Y = y + j;
    if ((unsigned)X >= kSpr || (unsigned)Y >= kSpr) continue;
    uint8_t *d = &dst[Y * 32 + X / 2];
    *d = (X & 1) ? (uint8_t)((*d & 0xF0) | v) : (uint8_t)((*d & 0x0F) | (v << 4));
  }
}
size_t slice(const cyd32_anim_t *a, uint16_t idx) {
  if (!a || !a->off || !a->delta || a->n < 2 || idx >= (uint16_t)(a->n - 1)) return 0;
  const uint32_t start = a->off[idx];
  const uint32_t next = (idx + 1u < (uint16_t)(a->n - 1)) ? a->off[idx + 1] : a->dlen;
  if (next < start || next > a->dlen) return 0;
  return (size_t)(next - start);
}
void apply(const uint8_t *d, size_t cap) {
  if (!d || cap < 3) return;
  const uint8_t nrect = d[2];
  const uint8_t *p = d + 3, *end = d + cap;
  roll(i4, (int8_t)d[0], (int8_t)d[1]);
  for (uint8_t r = 0; r < nrect; r++) {
    if (p + 4 > end) return;
    const int x = p[0], y = p[1], w = p[2], h = p[3];
    p += 4;
    const size_t nb = (size_t)((w + 1) / 2) * (size_t)h;
    if (p + nb > end) return;
    if (w && h && x < kSpr && y < kSpr && x + w <= kSpr && y + h <= kSpr) blit(i4, x, y, w, h, p);
    p += nb;
  }
}
void goto_frame(const cyd32_anim_t *a, uint16_t i) {
  if (!a || !i4) return;
  memcpy(i4, a->key, kI4);
  if (i >= a->n) i = a->n ? (uint16_t)(a->n - 1) : 0;
  for (uint16_t f = 1; f <= i; f++) apply(a->delta + a->off[f - 1], slice(a, (uint16_t)(f - 1)));
  frame = i;
  anim = a;
}
uint16_t zoom_now() {
  const uint8_t s = creature::size();
  return kZoom[s ? s - 1 : 0];
}
void paint() {
  if (!i4 || !rgb || !anim || !img) return;
  memcpy(draw, i4, kI4);
  uint16_t *px = (uint16_t *)rgb;
  uint8_t *al = rgb + kSpr * kSpr * 2;
  for (int y = 0; y < kSpr; y++) for (int x = 0; x < kSpr; x++) {
    const uint8_t b = draw[y * 32 + x / 2];
    const uint8_t idx = (x & 1) ? (b & 0x0f) : (b >> 4);
    const uint32_t c = anim->pal[idx];
    const int o = y * kSpr + x;
    px[o] = (uint16_t)((((c >> 16) & 0xF8) << 8) | (((c >> 8) & 0xFC) << 3) | ((c >> 3) & 0x1F));
    al[o] = (uint8_t)(c >> 24);
  }
  dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  dsc.header.cf = LV_COLOR_FORMAT_RGB565A8;
  dsc.header.flags = 0;
  dsc.header.w = kSpr;
  dsc.header.h = kSpr;
  dsc.header.stride = kSpr * 2;
  dsc.data_size = kRgb;
  dsc.data = rgb;
  lv_image_cache_drop(&dsc);
  lv_image_set_src(img, &dsc);
  uint16_t z = zoom_now(), sx = 256, sy = 256;
  feed::creatureScale(sx, sy);
  lv_image_set_pivot(img, kSpr / 2, kSpr);
  lv_image_set_scale_x(img, (uint16_t)((uint32_t)z * sx / 256u));
  lv_image_set_scale_y(img, (uint16_t)((uint32_t)z * sy / 256u));
}
void dye(lv_obj_t *o, uint16_t col) {
  if (!o) return;
  lv_obj_set_style_text_color(o, C(col), 0);
  lv_obj_set_style_border_color(o, C(col), 0);
}
void dye_tree(lv_obj_t *o, uint16_t col) {
  dye(o, col);
  if (!o) return;
  const uint32_t n = lv_obj_get_child_count(o);
  for (uint32_t i = 0; i < n; i++) dye(lv_obj_get_child(o, i), col);
}
lv_obj_t *lab(lv_obj_t *p, const char *t, int x, int y, const lv_font_t *font);
lv_obj_t *keycap(lv_obj_t *p, int x, int y, const char *ch, lv_obj_t **letter) {
  lv_obj_t *b = lv_obj_create(p);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, 13, 12);
  lv_obj_set_style_pad_all(b, 0, 0);
  lv_obj_set_style_radius(b, 0, 0);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *t = lv_label_create(b);
  lv_label_set_text(t, ch);
  lv_obj_set_style_text_font(t, &lv_font_unscii_8, 0);
  lv_obj_center(t);
  if (letter) *letter = t;
  return b;
}
void paint_row(Row &r, bool on) {
  if (!r.box) return;
  const uint16_t fg = on ? CYD32_COL_BG : CYD32_COL_CYAN;
  lv_obj_set_style_bg_color(r.box, C(on ? CYD32_COL_AMBER : CYD32_COL_BG), 0);
  lv_obj_set_style_bg_opa(r.box, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(r.box, on ? 0 : 1, 0);
  lv_obj_set_style_border_color(r.box, C(CYD32_COL_CYAN), 0);
  dye(r.chev, fg);
  if (r.chev) {
    if (on) lv_obj_remove_flag(r.chev, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(r.chev, LV_OBJ_FLAG_HIDDEN);
  }
  dye(r.name, fg);
  dye_tree(r.cap, fg);
  dye(r.arr, fg);
  if (r.okcap) {
    if (on) lv_obj_remove_flag(r.okcap, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(r.okcap, LV_OBJ_FLAG_HIDDEN);
    dye_tree(r.okcap, fg);
    dye(r.ok, fg);
    if (r.ok) {
      if (on) lv_obj_remove_flag(r.ok, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(r.ok, LV_OBJ_FLAG_HIDDEN);
    }
  }
}
void trait_line(char *out, size_t n, const char *const *names, int from, int count) {
  out[0] = 0;
  const uint8_t bits = creature::unlockedTraits();
  for (int i = 0; i < count; i++) {
    if (!(bits & (1u << (from + i)))) continue;
    if (out[0]) strncat(out, " ", n - strlen(out) - 1);
    strncat(out, names[i], n - strlen(out) - 1);
  }
}
Row make_row(lv_obj_t *p, int y, const char *title, const char *key, bool up) {
  Row r;
  r.box = lv_obj_create(p);
  lv_obj_set_pos(r.box, kRightX, y);
  lv_obj_set_size(r.box, kRightW, 24);
  lv_obj_set_style_pad_all(r.box, 0, 0);
  lv_obj_set_style_radius(r.box, 0, 0);
  lv_obj_remove_flag(r.box, LV_OBJ_FLAG_SCROLLABLE);
  r.chev = lab(r.box, ">", 5, 4, &lv_font_montserrat_14);
  r.name = lab(r.box, title, 17, 4, &lv_font_montserrat_14);
  r.cap = keycap(r.box, 97, 6, key, &r.key);
  r.arr = lab(r.box, up ? LV_SYMBOL_UP : LV_SYMBOL_DOWN, 112, 4, &lv_font_montserrat_14);
  r.okcap = keycap(r.box, 125, 6, "C", nullptr);
  r.ok = lab(r.box, "OK", 139, 6, &lv_font_unscii_8);
  return r;
}
void idle() {
  happy = hatching = false;
  const auto *spec = creature::spec();
  if (!spec) return;
  const uint8_t cth = creature::cthulhuStage();
  if (cth >= 5 && spec->cth_idle) goto_frame(spec->cth_idle, 0);
  else if (cth >= 1 && spec->cth_keys) goto_frame(spec->cth_keys, (uint16_t)(2 * cth - 1));
  else if (creature::size() <= 1 && spec->baby_idle) goto_frame(spec->baby_idle, 0);
  else if (spec->adult_idle) goto_frame(spec->adult_idle, 0);
}
void tick(lv_timer_t *) {
  const auto *spec = creature::spec();
  if (egg && creature::hatched()) { egg = false; hatching = true; if (spec) goto_frame(spec->hatch, 0); egg_until = lv_tick_get() + 400; }
  const bool hold = hatching && (int32_t)(lv_tick_get() - egg_until) < 0;
  if (i4 && anim && spec && anim->ms && anim != spec->cth_keys && !egg && !hold) {
    if ((uint16_t)(frame + 1) < anim->n) apply(anim->delta + anim->off[frame], slice(anim, frame)), frame++;
    else if (hatching || happy) idle();
    else { memcpy(i4, anim->key, kI4); frame = 0; }
  }
  if (feed::consumeChomp()) { creature::addXp(2); react = true; }
  if (react && !hatching && !happy && spec && creature::cthulhuStage() < 1) {
    react = false; happy = true;
    goto_frame(creature::size() <= 1 ? spec->baby_happy : spec->adult_happy, 0);
  }
  if (toast && toast_until && (int32_t)(lv_tick_get() - toast_until) >= 0) { toast_until = 0; lv_label_set_text(toast, ""); }
  if (name_l) lv_label_set_text(name_l, creature::name());
  if (stats_l) {
    char b[64];
    snprintf(b, sizeof b, "size %u   xp %lu\n3m %lu   24h %lu", creature::size(),
             (unsigned long)creature::xp(), (unsigned long)creature::recentCount(), (unsigned long)creature::uniqueCount());
    lv_label_set_text(stats_l, b);
  }
  if (tr0 && tr1) {
    const char *a[4] = {"TRK", "AP", "HOT", "OPEN"};
    const char *c[4] = {"2.4", "5", "6", "7"};
    char l0[40], l1[40];
    trait_line(l0, sizeof l0, a, 0, 4);
    trait_line(l1, sizeof l1, c, 4, 4);
    if (!l0[0] && !l1[0]) snprintf(l0, sizeof l0, "%s", creature::hatched() ? "hatched" : "egg");
    lv_label_set_text(tr0, l0);
    lv_label_set_text(tr1, l1);
  }
  paint_row(pet_row, focus == 0);
  paint_row(feed_row, focus == 1);
  paint();
}
lv_obj_t *lab(lv_obj_t *p, const char *t, int x, int y, const lv_font_t *font) {
  lv_obj_t *o = lv_label_create(p);
  lv_label_set_text(o, t);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_style_text_font(o, font, 0);
  return o;
}
}  // namespace

void crea_open(lv_obj_t *p) {
  parent = p;
  focus = 0;
  if (!pool) {
    pool = (uint8_t *)malloc(kI4 * 2 + kRgb);
    if (pool) { i4 = pool; draw = pool + kI4; rgb = pool + kI4 * 2; }
  }
  memset(&dsc, 0, sizeof dsc);
  img = lv_image_create(p);
  lv_obj_set_pos(img, kPivotX - kSpr / 2, kPivotY - kSpr);
  lv_obj_t *rule = lv_obj_create(p);
  lv_obj_set_pos(rule, 150, 20);
  lv_obj_set_size(rule, 1, 125);
  lv_obj_set_style_pad_all(rule, 0, 0);
  lv_obj_set_style_radius(rule, 0, 0);
  lv_obj_set_style_border_width(rule, 0, 0);
  lv_obj_set_style_bg_color(rule, C(CYD32_SONAR_G1), 0);
  lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
  lv_obj_remove_flag(rule, LV_OBJ_FLAG_SCROLLABLE);
  name_l = lab(p, "", kRightX, 18, &lv_font_montserrat_14);
  dye(name_l, CYD32_COL_WHITE);
  stats_l = lab(p, "", kRightX, 36, &lv_font_montserrat_12);
  lv_obj_set_width(stats_l, kRightW);
  dye(stats_l, CYD32_COL_WHITE);
  tr0 = lab(p, "", kRightX, 68, &lv_font_unscii_8);
  tr1 = lab(p, "", kRightX, 78, &lv_font_unscii_8);
  dye(tr0, CYD32_SONAR_G4);
  dye(tr1, CYD32_SONAR_G4);
  pet_row = make_row(p, 92, "PET", "F", true);
  feed_row = make_row(p, 120, "FEED", "X", false);
  toast = lab(p, "", 4, 20, &lv_font_unscii_8);
  dye(toast, CYD32_COL_AMBER);
  lv_obj_t *zcap = keycap(p, 262, 154, "Z", nullptr);
  dye_tree(zcap, CYD32_SONAR_G3);
  lv_obj_t *zlab = lab(p, "SONAR", 276, 156, &lv_font_unscii_8);
  dye(zlab, CYD32_SONAR_G3);
  const auto *spec = creature::spec();
  egg = !creature::hatched();
  if (egg && spec && spec->hatch) { hatching = false; goto_frame(spec->hatch, 0); }
  else idle();
  tmr = lv_timer_create(tick, 80, nullptr);
  tick(nullptr);
}
void crea_close() {
  feed::stop();
  if (tmr) { lv_timer_delete(tmr); tmr = nullptr; }
  img = name_l = stats_l = tr0 = tr1 = toast = parent = nullptr;
  pet_row = Row();
  feed_row = Row();
  anim = nullptr;
}
void crea_focus(int dir) { focus = dir < 0 ? 0 : 1; }
void crea_select() {
  if (focus == 0) {
    const int k = uic::petForget();
    creature::addXp(1);
    react = true;
    if (toast) {
      char t[24];
      snprintf(t, sizeof t, "FORGOT %d", k);
      lv_label_set_text(toast, t);
      toast_until = lv_tick_get() + 1500;
    }
  } else if (parent) {
    feed::Spec f{};
    const int vis = (int)((uint32_t)kSpr * zoom_now() / 256u);
    f.x0 = 300; f.y0 = 20; f.mouthX = kPivotX; f.mouthY = kPivotY - vis + vis / 3; f.arm = 7;
    f.frame = CYD32_COL_CYAN; f.rotor = CYD32_COL_WHITE; f.crumb = CYD32_COL_AMBER; f.text = CYD32_COL_OK;
    f.font = &lv_font_montserrat_12;
    feed::start(parent, f);
  }
}
