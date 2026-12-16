// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Headless node (no screen), e.g. ESP32-C5-DevKitC-1: env esp32c5-node.
// Compiled only with -DCYD32_NODE_HEADLESS; the display targets skip it.
//
// Off at boot: Wi-Fi stays off until a long press on BOOT.
//   hold 2 s   -> node on / off (encrypted beats to the paired receiver)
//   hold 6 s   -> 30 s pairing window as a node; the node starts on success
//   hold 12 s  -> wipe the link keys
// LED (RGB_BUILTIN when the board has one): off = idle, green blink = on air,
// blue blink = pairing, red blink = not paired / error, white flash = wiped.
// The LED also marks each threshold while BOOT is held (green, blue, white).
// Own devices only, no third-party capture. Nothing is logged but the state.
#ifdef CYD32_NODE_HEADLESS
#include <Arduino.h>
#include <WiFi.h>
#include "node_link.h"

#ifndef CYD32_BOOT_PIN
#define CYD32_BOOT_PIN 0
#endif

namespace {
constexpr uint32_t kToggleMs = 2000, kPairMs = 6000, kWipeMs = 12000;
constexpr uint32_t kSettleMs = 2500;  // pairing: quiet time with no second receiver
uint32_t pressT0 = 0, redUntil = 0, whiteUntil = 0, confirmSince = 0;
bool pressed = false, wifiOn = false;

void led(uint8_t r, uint8_t g, uint8_t b) {
#ifdef RGB_BUILTIN
  rgbLedWrite(RGB_BUILTIN, r, g, b);
#elif defined(LED_BUILTIN)
  digitalWrite(LED_BUILTIN, (r | g | b) ? HIGH : LOW);
#else
  (void)r; (void)g; (void)b;
#endif
}

bool wifiUp() {
  if (wifiOn) return true;
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  wifiOn = WiFi.mode(WIFI_STA);  // driver only: no SSID, no association
  return wifiOn;
}
void wifiDown() {
  node_link::stop();
  if (wifiOn) WiFi.mode(WIFI_OFF);
  wifiOn = false;
}

void report(const char *what) {
  const node_link::View v = node_link::view();
  Serial.printf("node: %s (state %u, ch %u, %d dBm, link address %02x:%02x:%02x:%02x:%02x:%02x)\n", what, (unsigned)v.st,
                (unsigned)v.channel, (int)v.dbm, v.self[0], v.self[1], v.self[2], v.self[3], v.self[4], v.self[5]);
}

void onRelease(uint32_t held, uint32_t now) {
  if (held >= kWipeMs) {
    wifiDown();
    node_link::wipeKeys();
    whiteUntil = now + 1500;
    report("keys wiped");
  } else if (held >= kPairMs) {
    if (!wifiUp() || !node_link::startPairing(cydlink::ROLE_NODE)) { wifiDown(); redUntil = now + 3000; }
    report("pairing");
  } else if (held >= kToggleMs) {
    if (node_link::view().st == node_link::TX) {
      wifiDown();
      report("off");
    } else if (wifiUp() && node_link::startNode() == node_link::TX) {
      report("on air");
    } else {
      report(node_link::view().st == node_link::NOT_PAIRED ? "not paired" : "error");
      wifiDown();
      redUntil = now + 3000;
    }
  }
}
}  // namespace

void setup() {
  Serial.begin(115200);
  pinMode(CYD32_BOOT_PIN, INPUT_PULLUP);
#if !defined(RGB_BUILTIN) && defined(LED_BUILTIN)
  pinMode(LED_BUILTIN, OUTPUT);
#endif
  led(0, 0, 0);
  Serial.println("node: idle (radio off). Hold BOOT 2 s = on/off, 6 s = pair, 12 s = wipe.");
}

void loop() {
  const uint32_t now = millis();
  const bool down = digitalRead(CYD32_BOOT_PIN) == LOW;
  if (down && !pressed) { pressed = true; pressT0 = now; }
  if (!down && pressed) {
    pressed = false;
    onRelease(now - pressT0, now);
  }
  node_link::loop(now);
  node_link::View v = node_link::view();
  // No screen to show the code: once exactly one receiver answered, the node
  // keeps listening a full kSettleMs so that a second receiver still aborts the
  // pairing; only then it saves and goes on air. No shortcut near the end of
  // the window: with less than kSettleMs left, the window closes first and the
  // pairing fails (node_link times it out), nothing is saved.
  if (v.st == node_link::PAIR_CONFIRM && v.role == cydlink::ROLE_NODE) {
    if (!confirmSince) confirmSince = now ? now : 1;
    if ((uint32_t)(now - confirmSince) >= kSettleMs) {
      confirmSince = 0;
      if (node_link::confirmPairing() && node_link::startNode() == node_link::TX) report("paired, on air");
      else { wifiDown(); redUntil = now + 3000; report("pairing failed"); }
      v = node_link::view();
    }
  } else if (confirmSince) {
    confirmSince = 0;
  }
  if (v.st == node_link::FAILED && wifiOn) {
    report(v.err);
    wifiDown();
    redUntil = now + 3000;
  }
  const bool blink = (now / 250) & 1;
  if (pressed) {
    const uint32_t h = now - pressT0;
    if (h >= kWipeMs) led(40, 40, 40);
    else if (h >= kPairMs) led(0, 0, 40);
    else if (h >= kToggleMs) led(0, 40, 0);
    else led(0, 0, 0);
  } else if ((int32_t)(whiteUntil - now) > 0) {
    led(40, 40, 40);
  } else if ((int32_t)(redUntil - now) > 0) {
    led(blink ? 40 : 0, 0, 0);
  } else if (v.st == node_link::TX) {
    led(0, (now % 1000) < 80 ? 40 : 0, 0);
  } else if (v.st == node_link::PAIRING || v.st == node_link::PAIR_CONFIRM) {
    led(0, 0, blink ? 40 : 0);
  } else {
    led(0, 0, 0);
  }
  delay(5);
}
#endif
