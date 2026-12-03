// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// PRESENCE screen state. Receive-only: the radio sits on the strongest beacon
// channel and reads CSI from HT-LTF of frames already in the air. No
// association, no ping, no transmit to fill a quiet room.
#pragma once
#include <stdint.h>
namespace presence {
enum Banner : uint8_t { CALME = 0, MOUVEMENT, PEU_DE_TRAMES };
const char *bannerText(Banner b);  // "CALME" / "MOUVEMENT" / "PAS ASSEZ DE TRAMES"
struct View {
  Banner banner;
  uint8_t channel;      // locked beacon channel, 0 when there is nothing to lock to
  bool listening;
  uint8_t learnLeftS;   // seconds still to learn an empty room; 0 once learned
  uint32_t frames;
};
void start();          // pause the scanners, then listen if memory and a beacon allow it
void stop();           // restore the scanners; never reboots
View poll(uint32_t now);
bool active();
}
