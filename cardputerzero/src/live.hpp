/* SPDX-License-Identifier: AGPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 CYD32 contributors */
#pragma once
#include <string>
bool live_start(const std::string &helper, const std::string &sysfs, std::string &err);
void live_poll();
void live_stop();
void live_set_status(const std::string &s);
const char *live_status();
// Header radio: "dongle absent", or "2.4 n  5 n  6 n" / "6 no".
const char *live_header_radio();
// 0 auto, 1 dongle, 2 built-in. Wi-Fi and Bluetooth are independent.
bool live_set_wifi_src(int which);
bool live_set_bt_src(int which);
const char *live_wifi_src();
const char *live_bt_src();
bool live_radio_up();
