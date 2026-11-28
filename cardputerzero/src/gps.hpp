/* SPDX-License-Identifier: AGPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 CYD32 contributors */
#pragma once
// Grove GPS, assumed NMEA 0183 at 9600 8N1. Absent hardware is not an error.
struct GpsView {
  const char *code;  // absent, unreadable, no-nmea, nmea, fix
};
GpsView gps_view();
