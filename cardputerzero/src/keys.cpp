// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// CardputerZero v5 keypad, from m5stack/m5stack-linux-dtoverlays
// modules/CardputerZero/cardputerzero-v5-overlay.dts (linux,keymap2),
// commit a3fd3e83c0247e16e194e7e40f7fc1f5be933dd4.
// The kernel emits the Fn-layer code. Outside a text field the plain
// letters are the same arrows: F up, Z left, X down, C right.
//
//   F / Fn+F   KEY_F 33 / KEY_UP 103       up
//   X / Fn+X   KEY_X 45 / KEY_DOWN 108     down
//   Z / Fn+Z   KEY_Z 44 / KEY_LEFT 105     back
//   C / Fn+C   KEY_C 46 / KEY_RIGHT 106    select
// Keys under the panel, no Fn: 4 sonar, 5 dash, 6 creature, 7 menu, 8 mode.
// Esc is timed in cz_take_esc. This table does not treat it as sonar.
// KEY_DVD (389) is the Fn key's own press and release. Both are ignored.
#include "keys.hpp"
#include "app.hpp"
#include <stdio.h>

namespace {
constexpr int kEsc = 1, k1 = 2, k2 = 3, k3 = 4, k4 = 5, k5 = 6, k6 = 7, k7 = 8, k8 = 9;
constexpr int kQ = 16, kE = 18, kEnter = 28, kF = 33, kH = 35, kZ = 44, kX = 45;
constexpr int kC = 46, kB = 48, kM = 50, kSpace = 57, kLeftBrace = 26, kRightBrace = 27, kA = 30;
constexpr int kUp = 103, kLeft = 105, kRight = 106, kDown = 108, kNextSong = 163;
constexpr int kFn = 389;  // KEY_DVD, the Fn key itself

int expect(int code, int act) { return cz_map_evdev(code) == act ? 0 : 1; }
bool typing = false;
bool esc_held = false;
uint32_t esc_ms = 0;
constexpr uint32_t kEscTapMs = 500;
}  // namespace

bool cz_take_esc(int code, int value, uint32_t now_ms) {
  if (code != kEsc) return false;
  if (value == 1) {
    esc_held = true;
    esc_ms = now_ms;
    return true;
  }
  if (value != 0) return true;
  if (!esc_held) return true;
  esc_held = false;
  if (now_ms - esc_ms < kEscTapMs) cz_esc_hint();
  return true;
}

void cz_text_entry(bool on) { typing = on; }

int cz_map_evdev(int code) {
  if (typing && (code == kF || code == kZ || code == kX || code == kC || code == kE)) return CZ_NONE;
  switch (code) {
    case kUp: case kF: return CZ_PREV;
    case kDown: case kX: return CZ_NEXT;
    case kLeft: case kZ: return CZ_BACK;
    case kRight: case kC: case kEnter: case kSpace: return CZ_SELECT;
    case k4: return CZ_HOME;
    case kEsc: return CZ_NONE;
    case k5: return CZ_TAB2;
    case k6: return CZ_TAB3;
    case k7: return CZ_TAB4;
    case k8: return CZ_MODE_NEXT;
    case k1: return CZ_TAB1;
    case k2: return CZ_TAB2;
    case k3: return CZ_TAB3;
    case kH: return CZ_HOME;
    case kM: case kRightBrace: return CZ_MODE_NEXT;
    case kLeftBrace: return CZ_MODE_PREV;
    case kB: return CZ_BEEP;
    case kA: return CZ_ABOUT;
    case kQ: return CZ_QUIT;
    case kFn: return CZ_NONE;
    default: return CZ_NONE;
  }
}

int cz_evdev_map_check() {
  int bad = 0;
  bad |= expect(kUp, CZ_PREV);
  bad |= expect(kF, CZ_PREV);
  bad |= expect(kDown, CZ_NEXT);
  bad |= expect(kX, CZ_NEXT);
  bad |= expect(kLeft, CZ_BACK);
  bad |= expect(kZ, CZ_BACK);
  bad |= expect(kRight, CZ_SELECT);
  bad |= expect(kC, CZ_SELECT);
  bad |= expect(kE, CZ_NONE);
  bad |= expect(kNextSong, CZ_NONE);
  bad |= expect(k4, CZ_HOME);
  bad |= expect(k5, CZ_TAB2);
  bad |= expect(k6, CZ_TAB3);
  bad |= expect(k7, CZ_TAB4);
  bad |= expect(k8, CZ_MODE_NEXT);
  bad |= expect(kQ, CZ_QUIT);
  bad |= expect(kEsc, CZ_NONE);
  bad |= expect(kFn, CZ_NONE);
  cz_text_entry(true);
  bad |= expect(kZ, CZ_NONE);
  bad |= expect(kX, CZ_NONE);
  bad |= expect(kC, CZ_NONE);
  bad |= expect(kF, CZ_NONE);
  bad |= expect(kLeft, CZ_BACK);
  bad |= expect(kUp, CZ_PREV);
  cz_text_entry(false);
  if (bad) fprintf(stderr, "evdev map check failed\n");
  else fprintf(stderr, "evdev map check ok\n");
  return bad ? 1 : 0;
}
