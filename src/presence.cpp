// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "presence.h"
#include "beep.h"
#include "hw.h"
#include "node_link.h"
#include "prox_beep.h"
#include "scanner.h"
#include <Arduino.h>
#include <esp_wifi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern "C" void cyd32PresenceCsi(void *, wifi_csi_info_t *data);
extern "C" void cyd32PresenceLinkCsi(void *, wifi_csi_info_t *data);
namespace {
// The summary is a few dozen bytes. SquachWatch rebooted the CYD when Bluetooth
// left only ~9 KB contiguous, which is too small for a full CSI matrix. This
// screen refuses that reboot: NimBLE is released first (see scanner) and the
// summary is allocated only when the largest free block is at least kNeed.
constexpr uint32_t kNeed = 2048;
constexpr uint32_t kLearnMs = 15000;
constexpr uint32_t kQuietMs = 2000;
constexpr uint8_t kSlots = cydlink::kMaxNodes;
struct Ws {
  int32_t learnSum;
  uint16_t learnN;
  int16_t baseline;
  uint8_t motion;
  bool learned;
  uint32_t learnT0;
};
// Slot 0 is AMBIENT; LINK uses one slot per whitelisted node.
Ws *ws = nullptr;
volatile int16_t amp[kSlots] = {};
volatile uint32_t frames[kSlots] = {};
volatile uint32_t lastAmpMs[kSlots] = {};
bool running = false, listening = false, held = false;
presence::Mode mode = presence::AMBIENT;
uint8_t channel = 0;
uint32_t toneMs = 0;

// Mean magnitude of the HT-LTF CSI; only the scalar is kept, the buffer
// belongs to the driver.
int16_t csiMean(const wifi_csi_info_t *data, bool &ok) {
  ok = false;
  if (!data || !data->buf || data->len < 4) return 0;
  const int i0 = data->first_word_invalid ? 4 : 0;
  if (i0 >= (int)data->len) return 0;
  int32_t sum = 0;
  int n = 0;
  for (int i = i0; i + 1 < (int)data->len; i += 2) {
    int re = data->buf[i], im = data->buf[i + 1];
    if (re < 0) re = -re;
    if (im < 0) im = -im;
    sum += re + im;
    n++;
  }
  if (n < 4) return 0;
  ok = true;
  return (int16_t)(sum / n);
}

void resetSlots() {
  for (uint8_t i = 0; i < kSlots; i++) { amp[i] = 0; frames[i] = 0; lastAmpMs[i] = 0; }
  if (ws) memset(ws, 0, sizeof(Ws) * kSlots);
}

bool csiOn(wifi_csi_cb_t cb) {
  wifi_csi_config_t cfg = {};
  cfg.lltf_en = false;
  cfg.htltf_en = true;          // HT-LTF only
  cfg.stbc_htltf2_en = false;
  cfg.ltf_merge_en = false;     // do not mix legacy LTF into the HT field
  cfg.channel_filter_en = false;
  cfg.manu_scale = false;
  cfg.shift = 0;
  return esp_wifi_set_csi_config(&cfg) == ESP_OK && esp_wifi_set_csi_rx_cb(cb, nullptr) == ESP_OK &&
         esp_wifi_set_csi(true) == ESP_OK;
}
void csiOff() {
  esp_wifi_set_csi(false);
  esp_wifi_set_csi_rx_cb(nullptr, nullptr);
}

// One learning / motion step for one slot. Returns true when it has a verdict.
bool step(Ws &w, int16_t a, uint32_t now, presence::View &v, bool &motion) {
  if (!w.learnT0) w.learnT0 = now;
  const uint32_t age = now - w.learnT0;
  if (!w.learned) {
    w.learnSum += a;
    if (w.learnN < 60000) w.learnN++;
    if (age >= kLearnMs && w.learnN >= 20) {
      w.baseline = (int16_t)(w.learnSum / (int32_t)w.learnN);
      w.learned = true;
      w.motion = 0;
    } else {
      const uint8_t left = age >= kLearnMs ? 0 : (uint8_t)((kLearnMs - age + 999) / 1000);
      if (left > v.learnLeftS) v.learnLeftS = left;
      return false;
    }
  }
  int d = (int)a - (int)w.baseline;
  if (d < 0) d = -d;
  const int thresh = (int)w.baseline / 6 + 4;
  if (d > thresh) {
    if (w.motion < 8) w.motion++;
  } else if (w.motion) {
    w.motion--;
  }
  motion = w.motion >= 3;
  return true;
}

void endMode() {
  csiOff();
  listening = false;
  node_link::stop();
}

bool hold() {
  if (!held) {
    held = true;
    const uint32_t largest = scanner::holdForPresence();
    if (!ws && largest >= kNeed) ws = (Ws *)malloc(sizeof(Ws) * kSlots);
  }
  if (!ws) return false;
  resetSlots();
  return true;
}

void startAmbient() {
  endMode();
  mode = presence::AMBIENT;
  channel = 0;
  if (!hold()) return;
  channel = scanner::strongestBeaconChannel();
  // No beacon, or the largest block cannot hold the summary: stay quiet.
  // Do not reboot and do not transmit to manufacture frames.
  if (!channel) return;
  if (!scanner::presenceListen(channel)) return;
  listening = csiOn(&cyd32PresenceCsi);
}

void startLink() {
  endMode();
  mode = presence::LINK;
  channel = 0;
  if (!hold()) return;
  if (node_link::startReceiver() != node_link::RX) return;
  channel = cydlink::kChannel;
  listening = csiOn(&cyd32PresenceLinkCsi);
}

void startNode() {
  endMode();
  mode = presence::NODE;
  channel = 0;
  if (!hold()) return;
  if (node_link::startNode() == node_link::TX) channel = cydlink::kChannel;
}

void startPair() {
  // Pair as a node when the node mode was on, as a receiver otherwise.
  const cydlink::Role role = mode == presence::NODE ? cydlink::ROLE_NODE : cydlink::ROLE_RECEIVER;
  endMode();
  mode = presence::PAIR;
  channel = 0;
  if (!hold()) return;
  if (node_link::startPairing(role)) channel = cydlink::kChannel;
}
}  // namespace

// C linkage: the Wi-Fi driver stores these as C function pointers.
extern "C" void cyd32PresenceCsi(void *, wifi_csi_info_t *data) {
  bool ok;
  const int16_t a = csiMean(data, ok);
  if (!ok) return;
  amp[0] = a;
  frames[0]++;
  lastAmpMs[0] = millis();
}
// LINK: the sender address is checked against the paired-node whitelist
// before the CSI buffer is read; any other frame is dropped right here.
extern "C" void cyd32PresenceLinkCsi(void *, wifi_csi_info_t *data) {
  if (!data) return;
  const int i = node_link::whitelistIndex(data->mac);
  if (i < 0 || i >= kSlots) return;
  bool ok;
  const int16_t a = csiMean(data, ok);
  if (!ok) return;
  amp[i] = a;
  frames[i]++;
  lastAmpMs[i] = millis();
}

namespace presence {
const char *bannerText(Banner b) {
  switch (b) {
    case MOTION: return "MOTION";
    case CALM: return "CALM";
    case NO_NODE: return "NO NODE SIGNAL";
    case NOT_PAIRED: return "NOT PAIRED";
    case NODE_TX: return "NODE ON AIR";
    case PAIRING: return "PAIRING";
    case PAIR_CODE: return "CHECK CODE";
    case PAIRED: return "PAIRED";
    case LINK_FAIL: return "LINK ERROR";
    default: return "NOT ENOUGH FRAMES";
  }
}
const char *bannerFor(const View &v) { return bannerText(v.banner); }
void stop() {
  if (!running && !ws && !held) return;
  endMode();
  mode = AMBIENT;
  free(ws);
  ws = nullptr;
  if (held) scanner::releasePresence();
  held = false;
  running = false;
}
void start() {
  if (running) stop();
  running = true;
  channel = 0;
  toneMs = 0;
  startAmbient();
}
void gesture(Gesture g) {
  if (!running) return;
  switch (g) {
    case G_LINK: if (mode == LINK) startAmbient(); else startLink(); break;
    case G_NODE: if (mode == NODE) startAmbient(); else startNode(); break;
    case G_PAIR:
      // Second hold while the code is shown = confirm on this device.
      if (mode == PAIR && node_link::view().st == node_link::PAIR_CONFIRM) node_link::confirmPairing();
      else if (mode == PAIR) startAmbient();
      else startPair();
      break;
    case G_WIPE:
      endMode();
      node_link::wipeKeys();
      startAmbient();
      break;
  }
}
View poll(uint32_t now) {
  View v{};
  v.mode = mode;
  v.channel = channel;
  v.listening = listening;
  v.banner = FEW_FRAMES;
  if (mode == NODE || mode == PAIR) {
    const node_link::View n = node_link::view();
    v.dbm = n.dbm;
    memcpy(v.mac, n.self, 6);
    v.code = n.code;
    v.pairLeftS = n.pairLeftS;
    switch (n.st) {
      case node_link::TX: v.banner = NODE_TX; v.frames = n.sent; break;
      case node_link::NOT_PAIRED: v.banner = NOT_PAIRED; break;
      case node_link::PAIRING: v.banner = PAIRING; break;
      case node_link::PAIR_CONFIRM: v.banner = PAIR_CODE; break;
      case node_link::PAIRED: v.banner = PAIRED; break;
      default: v.banner = LINK_FAIL; break;
    }
    return v;
  }
  if (mode == LINK) {
    const node_link::View n = node_link::view();
    v.nodes = n.nodes;
    if (n.st == node_link::NOT_PAIRED) { v.banner = NOT_PAIRED; return v; }
    if (n.st != node_link::RX || !listening || !ws) { v.banner = LINK_FAIL; return v; }
    // Our own node supplies the frames: no NOT ENOUGH FRAMES on this path.
    v.banner = NO_NODE;
    bool moving = false;
    for (uint8_t i = 0; i < n.nodes && i < kSlots; i++) {
      v.frames += frames[i];
      const uint32_t seen = lastAmpMs[i];
      if (!node_link::linkFresh(i, now) || !seen || (uint32_t)(now - seen) > kQuietMs) continue;
      v.live++;
      bool m = false;
      step(ws[i], amp[i], now, v, m);
      moving = moving || m;
    }
    if (!v.live) return v;
    v.banner = moving ? MOTION : CALM;  // a node still learning reads CALM
  } else {
    v.learnLeftS = 15;
    if (!listening || !ws) return v;
    const uint32_t seen = lastAmpMs[0];
    if (!seen || frames[0] < 8 || (uint32_t)(now - seen) > kQuietMs) return v;
    v.frames = frames[0];
    v.learnLeftS = 0;
    bool m = false;
    v.banner = CALM;  // no movement call until the empty room is learned
    if (step(ws[0], amp[0], now, v, m)) v.banner = m ? MOTION : CALM;
  }
#ifdef CYD32_HW_M5STACK_STOPWATCH
  // Speaker only when BEEP is already armed. The CYD has no speaker; its
  // screen pulses a ring instead.
  if (v.banner == MOTION && beep::enabled() && (uint32_t)(now - toneMs) >= 900) {
    toneMs = now;
    hw::beepTone(beep_rules::kToneHz, beep_rules::kToneMs);
  }
#endif
  return v;
}
void subText(const View &v, char *out, size_t n) {
  switch (v.mode) {
    case NODE:
      if (v.banner == NODE_TX)
        snprintf(out, n, "CH%u %ddBm %02X:%02X:%02X:%02X:%02X:%02X", (unsigned)v.channel, (int)v.dbm, v.mac[0], v.mac[1], v.mac[2],
                 v.mac[3], v.mac[4], v.mac[5]);
      else snprintf(out, n, v.banner == NOT_PAIRED ? "hold PAIR on both" : "node off");
      return;
    case PAIR:
      if (v.banner == PAIR_CODE) snprintf(out, n, "CODE %06lu  hold PAIR", (unsigned long)v.code);
      else if (v.banner == PAIRING) snprintf(out, n, "CH %u   %us", (unsigned)v.channel, (unsigned)v.pairLeftS);
      else if (v.banner == PAIRED) snprintf(out, n, "keys saved");
      else snprintf(out, n, "%s", node_link::view().err);
      return;
    case LINK:
      if (v.banner == NOT_PAIRED) snprintf(out, n, "no node paired");
      else if (v.learnLeftS) snprintf(out, n, "LINK %u/%u   %us", (unsigned)v.live, (unsigned)v.nodes, (unsigned)v.learnLeftS);
      else snprintf(out, n, "LINK %u/%u  CH %u", (unsigned)v.live, (unsigned)v.nodes, (unsigned)v.channel);
      return;
    default:
      if (!v.channel) snprintf(out, n, "no beacon");
      else if (v.learnLeftS) snprintf(out, n, "CH %u   %us", (unsigned)v.channel, (unsigned)v.learnLeftS);
      else snprintf(out, n, "CH %u", (unsigned)v.channel);
  }
}
bool active() { return running; }
}
