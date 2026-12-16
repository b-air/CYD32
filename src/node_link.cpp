// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "node_link.h"
#include "link_crypto.h"
#include "link_store.h"
#include <Arduino.h>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

// The only module that transmits on purpose. Rules (see docs/NODE-LINK.md):
//  - started by a gesture only, never at boot;
//  - EU country table (channels 1-13), 2.4 GHz only, power capped at 20 dBm;
//  - receive path: the sender address is checked against the whitelist
//    before anything else; unknown frames are dropped without a copy;
//  - no frame, CSI or RSSI value is stored; NVS holds keys only.
namespace {
using namespace cydlink;
constexpr char kBeatMagic[4] = {'C', 'Y', 'N', '1'};

node_link::State st = node_link::OFF;
const char *err = "";
bool nowUp = false;
wifi_mode_t savedMode = WIFI_MODE_NULL;
bool modeSaved = false;
int8_t dbmSet = 0;
uint8_t self[6] = {};

// Node role.
uint8_t peer[6] = {};
uint8_t nodeLmk[kKeyLen] = {};
uint32_t epoch = 0, seq = 0, lastTx = 0, sent = 0, sendErr = 0;  // epoch: NVS, +1 per start

// Receiver role. Written only while ESP-NOW is down; read by the Wi-Fi task.
link_store::Node wl[kMaxNodes];
volatile uint8_t wlN = 0;
// lastEpoch / lastSeq: the epoch stored in NVS and its counter; only these mark
// a link live. pendEpoch / pendSeq: a newer epoch seen by the Wi-Fi task, not
// yet stored. loop() stores it (never the Wi-Fi task) and only then promotes
// it, so an epoch lost to a power cut before the write was never shown live.
volatile uint32_t lastSeq[kMaxNodes];
volatile uint32_t lastEpoch[kMaxNodes];
volatile uint32_t pendEpoch[kMaxNodes];
volatile uint32_t pendSeq[kMaxNodes];
volatile bool epochDirty = false;
volatile uint32_t authMs[kMaxNodes];
uint32_t lastSaveTry = 0;
portMUX_TYPE rxMux = portMUX_INITIALIZER_UNLOCKED;

int indexOf(const uint8_t mac[6]) {
  const uint8_t n = wlN;
  for (uint8_t i = 0; i < n && i < kMaxNodes; i++)
    if (memcmp(wl[i].mac, mac, 6) == 0) return i;
  return -1;
}

// HMAC-SHA256(LMK, magic || epoch || seq), truncated.
bool beatTag(const uint8_t lmk[kKeyLen], uint32_t e, uint32_t s, uint8_t out[kTagLen]) {
  uint8_t msg[12], mac[32];
  memcpy(msg, kBeatMagic, 4);
  memcpy(msg + 4, &e, 4);
  memcpy(msg + 8, &s, 4);
  if (!link_crypto::hmac(lmk, kKeyLen, msg, sizeof msg, mac)) return false;
  memcpy(out, mac, kTagLen);
  link_crypto::wipe(mac, sizeof mac);
  return true;
}

void handleRecv(const uint8_t *mac, const uint8_t *data, int len) {
  if (!mac || !data || len <= 0) return;
  if (st == node_link::RX) {
    const int i = indexOf(mac);  // whitelist first: anything else is dropped here
    if (i < 0 || len != (int)sizeof(Beat)) return;
    Beat b;
    memcpy(&b, data, sizeof b);
    uint8_t want[kTagLen];
    // Only strictly increasing (epoch, seq) pairs: no resynchronisation, so a
    // recorded beat can never be replayed. A node bumps its epoch in NVS at
    // every start; the epoch stored here at LINK start counts as used up.
    const uint32_t e = b.epoch, s = b.seq;
    const bool newer = e > lastEpoch[i] || (e == lastEpoch[i] && s > lastSeq[i]);
    if (memcmp(b.magic, kBeatMagic, 4) != 0 || !newer || !beatTag(wl[i].lmk, e, s, want) ||
        !link_crypto::equal(want, b.tag, kTagLen))
      return;
    const uint32_t now = millis();
    portENTER_CRITICAL(&rxMux);
    if (e == lastEpoch[i] && s > lastSeq[i]) {
      lastSeq[i] = s;  // stored epoch: the link is live
      authMs[i] = now ? now : 1;
    } else if (e > lastEpoch[i] && (e > pendEpoch[i] || (e == pendEpoch[i] && s > pendSeq[i]))) {
      pendEpoch[i] = e;  // new epoch: live only once loop() has stored it
      pendSeq[i] = s;
      epochDirty = true;
    }
    portEXIT_CRITICAL(&rxMux);
    return;
  }
  // Nothing else is read.
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (info) handleRecv(info->src_addr, data, len);
}
#else
void onRecv(const uint8_t *mac, const uint8_t *data, int len) { handleRecv(mac, data, len); }
#endif

// HT20 MCS0 so every node frame carries an HT-LTF the receiver can read as
// CSI (ESP-NOW defaults to 1 Mbit/s DSSS, which has none).
bool setRate(const uint8_t *addr) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
  esp_now_rate_config_t rc = {};
  rc.phymode = WIFI_PHY_MODE_HT20;
  rc.rate = WIFI_PHY_RATE_MCS0_LGI;
  return esp_now_set_peer_rate_config(addr, &rc) == ESP_OK;
#else
  (void)addr;
  return esp_wifi_config_espnow_rate(WIFI_IF_STA, WIFI_PHY_RATE_MCS0_LGI) == ESP_OK;
#endif
}

bool fail(const char *why) {
  err = why;
  st = node_link::FAILED;
  return false;
}

// STA (not associated) on the link channel, EU table, 2.4 GHz, capped power.
bool radioUp() {
  wifi_mode_t m;
  if (esp_wifi_get_mode(&m) != ESP_OK) return fail("wifi off");
  if (!modeSaved) { savedMode = m; modeSaved = true; }
  esp_wifi_set_promiscuous(false);
  if (m != WIFI_MODE_STA && esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) return fail("sta mode");
#if SOC_WIFI_SUPPORT_5G
  if (esp_wifi_set_band_mode(WIFI_BAND_MODE_2G_ONLY) != ESP_OK) return fail("band");
#endif
  wifi_country_t c = {};
  memcpy(c.cc, "EU", 3);
  c.schan = 1;
  c.nchan = 13;
  c.max_tx_power = kTxDbmCap;
  c.policy = WIFI_COUNTRY_POLICY_MANUAL;
  if (esp_wifi_set_country(&c) != ESP_OK) return fail("country");
  if (esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK) return fail("channel");
  // Unit 0.25 dBm; the driver clamps to its own table, read back what it took.
  esp_wifi_set_max_tx_power((int8_t)(kTxDbm * 4));
  int8_t q = 0;
  dbmSet = esp_wifi_get_max_tx_power(&q) == ESP_OK ? (int8_t)(q / 4) : 0;
  if (dbmSet > kTxDbmCap) return fail("tx power");
  esp_wifi_get_mac(WIFI_IF_STA, self);
  if (esp_now_init() != ESP_OK) return fail("esp-now init");
  nowUp = true;
  esp_now_register_recv_cb(onRecv);
  return true;
}

void radioDown() {
  if (nowUp) {
    esp_now_unregister_recv_cb();
    esp_now_deinit();
    nowUp = false;
  }
  if (modeSaved) {
    wifi_mode_t m;
    if (esp_wifi_get_mode(&m) == ESP_OK && m != savedMode) esp_wifi_set_mode(savedMode);
    modeSaved = false;
  }
  dbmSet = 0;
}

bool addPeer(const uint8_t mac[6], const uint8_t *lmk) {
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = kChannel;
  p.ifidx = WIFI_IF_STA;
  p.encrypt = lmk != nullptr;
  if (lmk) memcpy(p.lmk, lmk, kKeyLen);
  const bool ok = esp_now_add_peer(&p) == ESP_OK;
  link_crypto::wipe(&p, sizeof p);
  return ok && setRate(mac);
}

}  // namespace

namespace node_link {
State startNode() {
  stop();
  uint8_t pmk[kKeyLen];
  if (!link_store::loadNode(peer, pmk, nodeLmk)) {
    st = NOT_PAIRED;
    return st;
  }
  // New epoch, written to NVS before the first beat (anti-replay).
  if (!link_store::nextEpoch(epoch)) {
    link_crypto::wipe(pmk, sizeof pmk);
    link_crypto::wipe(nodeLmk, sizeof nodeLmk);
    fail("nvs");
    return st;
  }
  bool ok = radioUp();
  if (ok && esp_now_set_pmk(pmk) != ESP_OK) ok = fail("pmk");
  link_crypto::wipe(pmk, sizeof pmk);
  if (ok && !addPeer(peer, nodeLmk)) ok = fail("peer");
  if (!ok) {
    radioDown();
    link_crypto::wipe(nodeLmk, sizeof nodeLmk);
    return st;
  }
  seq = 0;
  sent = sendErr = 0;
  lastTx = 0;
  st = TX;
  return st;
}

State startReceiver() {
  stop();
  uint8_t pmk[kKeyLen];
  link_store::Node tmp[kMaxNodes];
  const uint8_t n = link_store::loadReceiver(pmk, tmp);
  if (!n) {
    st = NOT_PAIRED;
    return st;
  }
  memcpy(wl, tmp, sizeof tmp);
  link_crypto::wipe(tmp, sizeof tmp);
  uint32_t ep[kMaxNodes] = {};
  link_store::loadEpochs(ep, n);
  for (uint8_t i = 0; i < kMaxNodes; i++) {
    lastEpoch[i] = ep[i];
    lastSeq[i] = UINT32_MAX;  // the stored epoch is closed: a node must start a new one
    pendEpoch[i] = ep[i];
    pendSeq[i] = UINT32_MAX;
    authMs[i] = 0;
  }
  epochDirty = false;
  lastSaveTry = 0;
  bool ok = radioUp();
  if (ok && esp_now_set_pmk(pmk) != ESP_OK) ok = fail("pmk");
  link_crypto::wipe(pmk, sizeof pmk);
  for (uint8_t i = 0; ok && i < n; i++) ok = addPeer(wl[i].mac, wl[i].lmk);
  if (!ok) {
    if (st != FAILED) fail("peer");
    radioDown();
    link_crypto::wipe(wl, sizeof wl);
    return st;
  }
  wlN = n;  // the whitelist goes live last
  st = RX;
  return st;
}

// Stores the newest epochs, then promotes them. NVS is written only here
// (loop() or stop()), only when an epoch changed (flash wear), and the dirty
// flag is cleared only after a successful write (retried every second).
static void persistEpochs(uint32_t now, bool force) {
  if (!epochDirty || (!force && lastSaveTry && (uint32_t)(now - lastSaveTry) < 1000)) return;
  lastSaveTry = now ? now : 1;
  uint32_t ep[kMaxNodes], sq[kMaxNodes];
  portENTER_CRITICAL(&rxMux);
  epochDirty = false;
  for (uint8_t i = 0; i < kMaxNodes; i++) {
    ep[i] = pendEpoch[i] > lastEpoch[i] ? pendEpoch[i] : lastEpoch[i];
    sq[i] = pendSeq[i];
  }
  portEXIT_CRITICAL(&rxMux);
  const bool ok = link_store::saveEpochs(ep, wlN);
  portENTER_CRITICAL(&rxMux);
  if (!ok) {
    epochDirty = true;  // keep it pending; nothing is promoted
  } else {
    for (uint8_t i = 0; i < kMaxNodes; i++) {
      if (ep[i] <= lastEpoch[i]) continue;
      // Promote the stored epoch. A newer one that arrived meanwhile stays pending.
      lastSeq[i] = pendEpoch[i] == ep[i] ? pendSeq[i] : sq[i];
      lastEpoch[i] = ep[i];
      if (pendEpoch[i] != ep[i]) epochDirty = true;
    }
  }
  portEXIT_CRITICAL(&rxMux);
}

void stop() {
  if (st == RX) persistEpochs(millis(), true);
  wlN = 0;
  radioDown();
  link_crypto::wipe(wl, sizeof wl);
  link_crypto::wipe(nodeLmk, sizeof nodeLmk);
  st = OFF;
}

void loop(uint32_t now) {
  if (st == RX) {
    persistEpochs(now, false);
    return;
  }
  if (st != TX || (uint32_t)(now - lastTx) < kTxPeriodMs) return;
  lastTx = now;
  Beat b;
  memcpy(b.magic, kBeatMagic, 4);
  b.epoch = epoch;
  b.seq = ++seq;
  if (!beatTag(nodeLmk, b.epoch, b.seq, b.tag)) { sendErr++; return; }
  if (esp_now_send(peer, reinterpret_cast<const uint8_t *>(&b), sizeof b) == ESP_OK) sent++;
  else sendErr++;
}

View view() {
  View v{};
  v.st = st;
  v.channel = st == OFF || st == NOT_PAIRED ? 0 : kChannel;
  v.dbm = dbmSet;
  v.nodes = wlN;
  v.sent = sent;
  v.sendErr = sendErr;
  v.err = err;
  memcpy(v.self, self, 6);
  return v;
}

int whitelistIndex(const uint8_t mac[6]) {
  if (st != RX || !mac) return -1;
  return indexOf(mac);
}

bool linkFresh(int idx, uint32_t now) {
  if (st != RX || idx < 0 || idx >= (int)wlN) return false;
  const uint32_t t = authMs[idx];
  return t && (uint32_t)(now - t) <= kFreshMs;
}
}
