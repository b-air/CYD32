/* SPDX-License-Identifier: AGPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 CYD32 contributors */
#pragma once
#include <stdint.h>
// Linux evdev codes from the CardputerZero v5 keypad (m5stack,tca8418c).
// Returns a CzAct. Safe to call before LVGL starts.
int cz_map_evdev(int code);
// When a text field is active, Z/X/C/F type. Arrow codes still navigate.
void cz_text_entry(bool on);
// 0 when the v5 arrow layer, the letter layer, and keys 4–8 match CzAct.
int cz_evdev_map_check();
// Esc is not a sonar key. value is the evdev value: 1 press, 0 release, 2 repeat.
// A release sooner than 500 ms calls cz_esc_hint(). A longer hold does nothing,
// so APPLaunch can still deliver SIGTERM. Never grabs the keypad.
bool cz_take_esc(int code, int value, uint32_t now_ms);
void cz_esc_hint();
