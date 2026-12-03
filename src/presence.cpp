// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "presence.h"
#include "beep.h"
#include "hw.h"
#include "prox_beep.h"
#include "scanner.h"
#include <Arduino.h>
#include <esp_wifi.h>
#include <stdlib.h>
#include <string.h>
namespace {
// The summary is a few dozen bytes. SquachWatch rebooted the CYD when Bluetooth
// left only ~9 KB contiguous, which is too small for a full CSI matrix. This
// screen refuses that reboot: NimBLE is released first (see scanner) and the
// summary is allocated only when the largest free block is at least kNeed.
constexpr uint32_t kNeed = 2048;
constexpr uint32_t kLearnMs = 15000;
constexpr uint32_t kQuietMs = 2000;
struct Ws {
  int32_t learnSum;
  uint16_t learnN;
  int16_t baseline;
  uint8_t motion;
  bool learned;
  uint32_t learnT0;
};
Ws *ws = nullptr;
volatile int16_t amp = 0;
volatile uint32_t frames = 0;
volatile uint32_t lastAmpMs = 0;
bool running = false, listening = false;
uint8_t channel = 0;
uint32_t toneMs = 0;
}  // namespace

// Mean magnitude of the HT-LTF CSI the driver just handed us. The buffer
// belongs to the driver; only the scalar is kept. C linkage: the Wi-Fi
// driver stores this as a C function pointer.
extern "C" void cyd32PresenceCsi(void *, wifi_csi_info_t *data) {
  if (!data || !data->buf || data->len < 4) return;
  const int i0 = data->first_word_invalid ? 4 : 0;
  if (i0 >= (int)data->len) return;
  int32_t sum = 0;
  int n = 0;
  for (int i = i0; i + 1 < (int)data->len; i += 2) {
    int re = data->buf[i], im = data->buf[i + 1];
    if (re < 0) re = -re;
    if (im < 0) im = -im;
    sum += re + im;
    n++;
  }
  if (n < 4) return;
  amp = (int16_t)(sum / n);
  frames++;
  lastAmpMs = millis();
}
namespace presence {
const char *bannerText(Banner b) {
  if (b == MOUVEMENT) return "MOUVEMENT";
  if (b == CALME) return "CALME";
  return "PAS ASSEZ DE TRAMES";
}
void stop() {
  if (!running && !ws) return;
  esp_wifi_set_csi(false);
  esp_wifi_set_csi_rx_cb(nullptr, nullptr);
  listening = false;
  free(ws);
  ws = nullptr;
  scanner::releasePresence();
  running = false;
}
void start() {
  if (running) stop();
  running = true;
  listening = false;
  channel = 0;
  frames = 0;
  amp = 0;
  lastAmpMs = 0;
  toneMs = 0;
  const uint32_t largest = scanner::holdForPresence();
  channel = scanner::strongestBeaconChannel();
  // No beacon, or the largest block cannot hold the summary: stay quiet.
  // Do not reboot and do not transmit to manufacture frames.
  if (!channel || largest < kNeed) return;
  ws = (Ws *)malloc(sizeof(Ws));
  if (!ws) return;
  memset(ws, 0, sizeof *ws);
  if (!scanner::presenceListen(channel)) return;
  wifi_csi_config_t cfg = {};
  cfg.lltf_en = false;
  cfg.htltf_en = true;          // HT-LTF only
  cfg.stbc_htltf2_en = false;
  cfg.ltf_merge_en = false;     // do not mix legacy LTF into the HT field
  cfg.channel_filter_en = false;
  cfg.manu_scale = false;
  cfg.shift = 0;
  if (esp_wifi_set_csi_config(&cfg) != ESP_OK) return;
  if (esp_wifi_set_csi_rx_cb(&cyd32PresenceCsi, nullptr) != ESP_OK) return;
  if (esp_wifi_set_csi(true) != ESP_OK) return;
  listening = true;
}
View poll(uint32_t now) {
  View v{};
  v.channel = channel;
  v.frames = frames;
  v.listening = listening;
  v.learnLeftS = 15;
  v.banner = PEU_DE_TRAMES;
  if (!listening || !ws) return v;
  const uint32_t seen = lastAmpMs;
  if (!seen || frames < 8 || (uint32_t)(now - seen) > kQuietMs) return v;
  if (!ws->learnT0) ws->learnT0 = now;
  const uint32_t age = now - ws->learnT0;
  if (!ws->learned) {
    ws->learnSum += amp;
    if (ws->learnN < 60000) ws->learnN++;
    if (age >= kLearnMs && ws->learnN >= 20) {
      ws->baseline = (int16_t)(ws->learnSum / (int32_t)ws->learnN);
      ws->learned = true;
      ws->motion = 0;
    } else {
      v.learnLeftS = age >= kLearnMs ? 0 : (uint8_t)((kLearnMs - age + 999) / 1000);
      v.banner = CALME;  // no movement call until the empty room is learned
      return v;
    }
  }
  v.learnLeftS = 0;
  int d = (int)amp - (int)ws->baseline;
  if (d < 0) d = -d;
  const int thresh = (int)ws->baseline / 6 + 4;
  if (d > thresh) {
    if (ws->motion < 8) ws->motion++;
  } else if (ws->motion) {
    ws->motion--;
  }
  v.banner = ws->motion >= 3 ? MOUVEMENT : CALME;
#ifdef CYD32_HW_M5STACK_STOPWATCH
  // Speaker only when BEEP is already armed. The CYD has no speaker; its
  // screen pulses a ring instead.
  if (v.banner == MOUVEMENT && beep::enabled() && (uint32_t)(now - toneMs) >= 900) {
    toneMs = now;
    hw::beepTone(beep_rules::kToneHz, beep_rules::kToneMs);
  }
#endif
  return v;
}
bool active() { return running; }
}
