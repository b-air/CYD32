// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// PRESENCE screen state. Default (AMBIENT): receive-only; the radio sits on
// the strongest beacon channel and reads CSI from HT-LTF of frames already in
// the air. No association, no ping, no transmit to fill a quiet room.
// Optional node link (off at boot, gestures only; see docs/NODE-LINK.md):
//  - NODE: this device sends encrypted ESP-NOW beats to its paired receiver;
#pragma once
#include <stddef.h>
#include <stdint.h>
namespace presence {
enum Banner : uint8_t { CALM = 0, MOTION, FEW_FRAMES, NOT_PAIRED, NODE_TX, LINK_FAIL };
const char *bannerText(Banner b);
enum Mode : uint8_t { AMBIENT = 0, NODE };
// Explicit gestures from the screen (a long hold, see kHoldMs). Holding the
// active mode's button again goes back to AMBIENT.
enum Gesture : uint8_t { G_NODE = 0 };
constexpr uint32_t kHoldMs = 1500;
inline uint32_t holdMs(Gesture) { return kHoldMs; }
struct View {
  Banner banner;
  Mode mode;
  uint8_t channel;      // locked beacon channel, 0 when there is nothing to lock to
  bool listening;
  uint8_t learnLeftS;   // seconds still to learn an empty room; 0 once learned
  uint32_t frames;
  int8_t dbm;           // NODE: transmit power set
  uint8_t mac[6];       // NODE: this device's link address
};
void start();          // AMBIENT: pause the scanners, then listen if memory and a beacon allow it
void stop();           // restore the scanners; never reboots
void gesture(Gesture g);
View poll(uint32_t now);
bool active();
// One-line status under the banner ("CH 6   12s").
void subText(const View &v, char *out, size_t n);
const char *bannerFor(const View &v);
}
