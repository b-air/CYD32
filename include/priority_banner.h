// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Pure-logic priority banner queue and text formatter, shared by CYD,
// StopWatch and CardputerZero. No LVGL or Arduino dependency so it is tested
// directly on the host. RAM only, bounded queue, no persistence.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "detections.h"
namespace banner {
// Tunable timings (ms). Easy to adjust after hardware tests.
constexpr uint32_t kDurationMs = 6000;     // 6 s auto-close
constexpr uint32_t kCooldownMs = 10000;    // 10 s minimum gap between banners
constexpr uint32_t kBootGraceMs = 15000;   // 15 s after boot: group into summary
constexpr uint32_t kTouchGuardMs = 400;    // ignore touch / A-close in first 400 ms
constexpr uint32_t kVisibleMs = 60000;     // drop queued items no longer visible
constexpr int kQueueMax = 16;              // bounded pending queue in RAM
constexpr size_t kTextMax = 32;            // <= 30 chars + NUL

enum Style : uint8_t { STYLE_NORMAL = 0, STYLE_DRONE = 1 };

struct Event {
  uint32_t id;
  uint32_t ms;
  det::Kind kind;
  uint8_t badges;
  uint8_t maker;
};

struct View {
  bool visible;
  Style style;
  char title[kTextMax];
  char advice[kTextMax];
};

// True when a detection is allowed to trigger a priority banner.
// LOW_CONF, SKIM and unconfirmed PLAUD are never eligible.
bool isEligible(det::Kind kind, uint8_t badges, uint8_t maker);
inline bool isEligible(const det::Entry &e) { return isEligible(e.kind, e.badges, e.maker); }

// Format a single event or a multi-device summary.
// czTarget: true on CardputerZero ("Review them on DASH."), false on
// CYD/StopWatch ("Review them in DASH > LOG.").
void formatSingle(const Event &ev, View &out);
void formatSummary(uint16_t count, bool czTarget, View &out);

class Queue {
 public:
  void reset(uint32_t bootMs = 0, bool czTarget = false);
  // Push a newly eligible event (deduplicated per id while pending).
  void push(const Event &ev);
  // Advance state machine. suppressed: true during BOOT, UPDATE_CONFIRM, OTA,
  // PRESENCE, or CardputerZero help/ESC overlays. isVisible(id, now) returns
  // true if the device is still visible (within kVisibleMs); nullptr treats
  // events newer than kVisibleMs as visible.
  // Returns true if the displayed View changed.
  bool tick(uint32_t now, bool suppressed, bool (*isVisible)(uint32_t id, uint32_t now) = nullptr);
  // True when a banner is active and past the 400 ms accidental-dismiss guard.
  bool canDismiss(uint32_t now) const;
  // Dismiss the active banner (if visible and past guard, or force=true).
  // Returns true if a banner was dismissed.
  bool dismiss(uint32_t now, bool force = false);
  const View &view() const { return cur_; }
  bool visible() const { return cur_.visible; }
  uint16_t pendingCount() const { return pendingTotal_; }

 private:
  void pruneStale(uint32_t now, bool (*isVisible)(uint32_t id, uint32_t now));
  void showNext(uint32_t now);
  View cur_{};
  Event pending_[kQueueMax]{};
  int pendingN_ = 0;
  uint16_t pendingTotal_ = 0;
  uint32_t bootMs_ = 0;
  uint32_t shownAt_ = 0;
  uint32_t closedAt_ = 0;
  bool everClosed_ = false;
  bool czTarget_ = false;
};
}  // namespace banner
