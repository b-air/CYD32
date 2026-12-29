// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "priority_banner.h"
#include <stdio.h>
#include <string.h>
namespace banner {
bool isEligible(det::Kind kind, uint8_t badges, uint8_t maker) {
  if (kind == det::DRONE) return true;
  // SKIM does not hide reliable evidence from the same device. A SKIM-only
  // device still fails the checks below.
  if (badges & sig::LOW_CONF) return false;
  if (maker == sig::MAKER_PLAUD) return false;
  return (badges & (sig::TRK | sig::META | sig::FLOCK | sig::WATCH)) != 0;
}

void formatSingle(const Event &ev, View &out) {
  memset(&out, 0, sizeof out);
  out.visible = true;
  if (ev.kind == det::DRONE) {
    out.style = STYLE_DRONE;
    snprintf(out.title, sizeof out.title, "Drone Remote ID received");
    snprintf(out.advice, sizeof out.advice, "Look up. It may not be close.");
    return;
  }
  out.style = STYLE_NORMAL;
  if (ev.badges & sig::TRK) {
    snprintf(out.title, sizeof out.title, "Item tracker nearby");
    snprintf(out.advice, sizeof out.advice, "Check your bag if it follows.");
    return;
  }
  const char *mk = sig::makerName(ev.maker);
  if (!mk[0]) {
    if (ev.badges & sig::FLOCK) mk = "Flock";
    else if (ev.badges & sig::META) mk = "Meta";
    else mk = "Tagged";
  }
  snprintf(out.title, sizeof out.title, "%s signal nearby", mk);
  snprintf(out.advice, sizeof out.advice, "Maker ID only. Look around.");
}

void formatSummary(uint16_t count, bool czTarget, View &out) {
  memset(&out, 0, sizeof out);
  out.visible = true;
  out.style = STYLE_NORMAL;
  snprintf(out.title, sizeof out.title, "%u new signals nearby", (unsigned)count);
  snprintf(out.advice, sizeof out.advice, czTarget ? "Review them on DASH." : "Review them in DASH > LOG.");
}

void Queue::reset(uint32_t bootMs, bool czTarget) {
  memset(&cur_, 0, sizeof cur_);
  pendingN_ = 0;
  pendingTotal_ = 0;
  bootMs_ = bootMs;
  shownAt_ = 0;
  closedAt_ = 0;
  everClosed_ = false;
  czTarget_ = czTarget;
}

bool Queue::push(const Event &ev) {
  if (!isEligible(ev.kind, ev.badges, ev.maker)) return true;
  for (int i = 0; i < pendingN_; i++) {
    if (pending_[i].id == ev.id) {
      pending_[i] = ev;
      return true;
    }
  }
  if (pendingN_ >= kQueueMax) return false;
  pending_[pendingN_++] = ev;
  pendingTotal_ = (uint16_t)pendingN_;
  return true;
}

void Queue::pruneStale(uint32_t now, bool (*isVisible)(uint32_t id, uint32_t now),
                       void (*onExpired)(uint32_t id)) {
  int w = 0;
  for (int i = 0; i < pendingN_; i++) {
    const bool fresh = (uint32_t)(now - pending_[i].ms) <= kVisibleMs;
    const bool vis = isVisible ? isVisible(pending_[i].id, now) : fresh;
    if (vis && fresh) {
      if (w != i) pending_[w] = pending_[i];
      w++;
    } else if (onExpired) {
      onExpired(pending_[i].id);
    }
  }
  pendingN_ = w;
  pendingTotal_ = (uint16_t)pendingN_;
}

void Queue::showNext(uint32_t now) {
  if (pendingTotal_ == 0 || pendingN_ == 0) return;
  if (pendingTotal_ == 1) {
    formatSingle(pending_[0], cur_);
  } else {
    formatSummary(pendingTotal_, czTarget_, cur_);
  }
  pendingN_ = 0;
  pendingTotal_ = 0;
  shownAt_ = now;
}

bool Queue::tick(uint32_t now, bool suppressed, bool (*isVisible)(uint32_t id, uint32_t now),
                 void (*onExpired)(uint32_t id)) {
  bool changed = false;
  if (cur_.visible) {
    if (suppressed || (uint32_t)(now - shownAt_) >= kDurationMs) {
      cur_.visible = false;
      closedAt_ = now;
      everClosed_ = true;
      changed = true;
    }
    return changed;
  }
  if (suppressed) return false;
  // Group the first kBootGraceMs after boot before showing the first banner.
  if ((uint32_t)(now - bootMs_) < kBootGraceMs) return false;
  if (everClosed_ && (uint32_t)(now - closedAt_) < kCooldownMs) return false;
  pruneStale(now, isVisible, onExpired);
  if (pendingTotal_ == 0) return false;
  showNext(now);
  return true;
}

bool Queue::canDismiss(uint32_t now) const {
  return cur_.visible && (uint32_t)(now - shownAt_) >= kTouchGuardMs;
}

bool Queue::dismiss(uint32_t now, bool force) {
  if (!cur_.visible) return false;
  if (!force && !canDismiss(now)) return false;
  cur_.visible = false;
  closedAt_ = now;
  everClosed_ = true;
  return true;
}
}  // namespace banner
