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
constexpr char kHelloMagic[6] = {'C', 'Y', 'D', '3', '2', 'P'};
constexpr char kKeyMagic[6] = {'C', 'Y', 'D', '3', '2', 'K'};
constexpr char kCommitMagic[6] = {'C', 'Y', 'D', '3', '2', 'C'};
const uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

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

// Pairing (RAM only, wiped when the window ends).
struct Pair {
  Role role;
  uint32_t t0, lastHello;
  uint8_t priv[32], pub[32];
  bool havePeer, conflict, pmkOk, haveCommit;
  uint8_t commit[32], peerCommit[32], commitMac[6];
  uint8_t peerMac[6], peerPub[32];
  uint8_t shared[32], lmk[kKeyLen], pmk[kKeyLen];
  uint32_t code;
  KeyMsg keyMsg;
} pr;
// One-slot mailbox from the Wi-Fi task to loop(): the crypto runs in loop().
volatile bool inFull = false;
uint8_t inMac[6];
uint8_t inBuf[sizeof(KeyMsg)];
uint8_t inLen = 0;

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
  // Outside a pairing window nothing else is read.
  if ((st != node_link::PAIRING && st != node_link::PAIR_CONFIRM) || inFull) return;
  const bool hello = len == (int)sizeof(Hello) && memcmp(data, kHelloMagic, 6) == 0;
  const bool commit = len == (int)sizeof(Commit) && memcmp(data, kCommitMagic, 6) == 0;
  const bool key = len == (int)sizeof(KeyMsg) && memcmp(data, kKeyMagic, 6) == 0;
  if (!hello && !commit && !key) return;
  memcpy(inMac, mac, 6);
  memcpy(inBuf, data, len);
  inLen = (uint8_t)len;
  inFull = true;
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

void wipePair() {
  link_crypto::wipe(&pr, sizeof pr);
  inFull = false;
  link_crypto::wipe(inBuf, sizeof inBuf);
}

// transcript = pubReceiver || pubNode || macReceiver || macNode
size_t transcript(uint8_t *t) {
  const bool rx = pr.role == ROLE_RECEIVER;
  memcpy(t, rx ? pr.pub : pr.peerPub, 32);
  memcpy(t + 32, rx ? pr.peerPub : pr.pub, 32);
  memcpy(t + 64, rx ? self : pr.peerMac, 6);
  memcpy(t + 70, rx ? pr.peerMac : self, 6);
  return 76;
}
bool derive(const char *label, const uint8_t *extra, size_t extraLen, uint8_t out[32]) {
  uint8_t m[12 + 76 + kKeyLen];
  const size_t l = strlen(label);
  memcpy(m, label, l);
  size_t n = l + transcript(m + l);
  if (extra) { memcpy(m + n, extra, extraLen); n += extraLen; }
  const bool ok = link_crypto::hmac(pr.shared, 32, m, n, out);
  link_crypto::wipe(m, sizeof m);
  return ok;
}

void pairFail(const char *why) {
  wipePair();
  radioDown();
  err = why;
  st = node_link::FAILED;
}

bool commitOf(const uint8_t pub[32], uint8_t out[32]) {
  static const uint8_t k[] = {'C', 'Y', 'D', '3', '2', '-', 'C', 'O', 'M', 'M', 'I', 'T'};
  return link_crypto::hmac(k, sizeof k, pub, 32, out);
}

void sendPairFrames() {
  Commit c;
  memcpy(c.magic, kCommitMagic, 6);
  c.ver = kPairVer;
  c.role = pr.role;
  memcpy(c.hash, pr.commit, 32);
  esp_now_send(kBroadcast, reinterpret_cast<const uint8_t *>(&c), sizeof c);
  // Reveal the public key only once the other side is committed to its own.
  if (!pr.haveCommit) return;
  Hello h;
  memcpy(h.magic, kHelloMagic, 6);
  h.ver = kPairVer;
  h.role = pr.role;
  memcpy(h.pub, pr.pub, 32);
  esp_now_send(kBroadcast, reinterpret_cast<const uint8_t *>(&h), sizeof h);
  if (pr.role == ROLE_RECEIVER && pr.havePeer)
    esp_now_send(kBroadcast, reinterpret_cast<const uint8_t *>(&pr.keyMsg), sizeof pr.keyMsg);
}

void onPeerCommit(const uint8_t mac[6], const Commit &c) {
  if (c.ver != kPairVer || c.role == pr.role || (c.role != ROLE_RECEIVER && c.role != ROLE_NODE)) return;
  if (pr.haveCommit) {
    // A second device, or a changed commitment, in the same window: refuse.
    if (memcmp(mac, pr.commitMac, 6) != 0 || memcmp(c.hash, pr.peerCommit, 32) != 0) pr.conflict = true;
    return;
  }
  memcpy(pr.commitMac, mac, 6);
  memcpy(pr.peerCommit, c.hash, 32);
  pr.haveCommit = true;
}

void onPeerHello(const uint8_t mac[6], const Hello &h) {
  if (h.ver != kPairVer || h.role == pr.role || (h.role != ROLE_RECEIVER && h.role != ROLE_NODE)) return;
  if (!pr.haveCommit) return;  // a key that was not committed first is ignored
  uint8_t want[32];
  const bool committed = memcmp(mac, pr.commitMac, 6) == 0 && commitOf(h.pub, want) && link_crypto::equal(want, pr.peerCommit, 32);
  link_crypto::wipe(want, sizeof want);
  if (!committed) {
    pr.conflict = true;  // another device, or a key that does not match its commitment
    return;
  }
  if (pr.havePeer) {
    // A second device answering in the same window: refuse rather than guess.
    if (memcmp(mac, pr.peerMac, 6) != 0 || memcmp(h.pub, pr.peerPub, 32) != 0) pr.conflict = true;
    return;
  }
  memcpy(pr.peerMac, mac, 6);
  memcpy(pr.peerPub, h.pub, 32);
  if (!link_crypto::shared(pr.priv, pr.peerPub, pr.shared)) { pairFail("bad key"); return; }
  link_crypto::wipe(pr.priv, sizeof pr.priv);
  uint8_t o[32];
  if (!derive("CYD32-LMK", nullptr, 0, o)) { pairFail("crypto"); return; }
  memcpy(pr.lmk, o, kKeyLen);
  if (!derive("CYD32-SAS", nullptr, 0, o)) { pairFail("crypto"); return; }
  pr.code = (((uint32_t)o[0] << 24) | ((uint32_t)o[1] << 16) | ((uint32_t)o[2] << 8) | o[3]) % 1000000u;
  if (pr.role == ROLE_RECEIVER) {
    // Install PMK: read it, or draw a new one now (stored only on confirm).
    if (!link_store::readReceiverPmk(pr.pmk)) link_crypto::random(pr.pmk, kKeyLen);
    if (!derive("CYD32-WRAP", nullptr, 0, o)) { pairFail("crypto"); return; }
    KeyMsg &k = pr.keyMsg;
    memcpy(k.magic, kKeyMagic, 6);
    k.ver = 1;
    k.role = ROLE_RECEIVER;
    memcpy(k.dst, pr.peerMac, 6);
    for (size_t i = 0; i < kKeyLen; i++) k.wrapped[i] = pr.pmk[i] ^ o[i];
    if (!derive("CYD32-TAG", k.wrapped, kKeyLen, o)) { pairFail("crypto"); return; }
    memcpy(k.tag, o, sizeof k.tag);
    pr.pmkOk = true;
  }
  link_crypto::wipe(o, sizeof o);
  pr.havePeer = true;
}

void onKeyMsg(const uint8_t mac[6], const KeyMsg &k) {
  if (pr.role != ROLE_NODE || !pr.havePeer || pr.pmkOk || k.ver != 1 || k.role != ROLE_RECEIVER) return;
  if (memcmp(mac, pr.peerMac, 6) != 0 || memcmp(k.dst, self, 6) != 0) return;
  uint8_t o[32];
  if (!derive("CYD32-TAG", k.wrapped, kKeyLen, o) || !link_crypto::equal(o, k.tag, sizeof k.tag)) {
    link_crypto::wipe(o, sizeof o);
    return;
  }
  if (!derive("CYD32-WRAP", nullptr, 0, o)) { pairFail("crypto"); return; }
  for (size_t i = 0; i < kKeyLen; i++) pr.pmk[i] = k.wrapped[i] ^ o[i];
  link_crypto::wipe(o, sizeof o);
  pr.pmkOk = true;
}

void pairLoop(uint32_t now) {
  if ((uint32_t)(now - pr.t0) >= kPairWindowMs) { pairFail("timeout"); return; }
  if (inFull) {
    uint8_t mac[6], buf[sizeof(KeyMsg)];
    const uint8_t len = inLen;
    memcpy(mac, inMac, 6);
    memcpy(buf, inBuf, len);
    inFull = false;
    if (len == sizeof(Commit) && memcmp(buf, kCommitMagic, 6) == 0) {
      Commit c;
      memcpy(&c, buf, sizeof c);
      onPeerCommit(mac, c);
    } else if (len == sizeof(Hello) && memcmp(buf, kHelloMagic, 6) == 0) {
      Hello h;
      memcpy(&h, buf, sizeof h);
      onPeerHello(mac, h);
    } else if (len == sizeof(KeyMsg)) {
      KeyMsg k;
      memcpy(&k, buf, sizeof k);
      onKeyMsg(mac, k);
    }
    link_crypto::wipe(buf, sizeof buf);
    if (st == node_link::FAILED) return;
  }
  if (pr.conflict) { pairFail("two devices"); return; }
  if (st == node_link::PAIRING && pr.havePeer && pr.pmkOk) st = node_link::PAIR_CONFIRM;
  if ((uint32_t)(now - pr.lastHello) >= kPairHelloMs) {
    pr.lastHello = now;
    sendPairFrames();  // keep answering until the window ends: the other side may be slower
  }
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

bool startPairing(Role role) {
  stop();
  if (role != ROLE_RECEIVER && role != ROLE_NODE) return false;
  wipePair();
  // RFC 7748 / RFC 4231 known answers on this board's crypto path first.
  if (!link_crypto::selfTest()) {
    err = "self-test";
    st = FAILED;
    return false;
  }
  if (!radioUp()) { radioDown(); return false; }
  // Wi-Fi is started, so the RNG is a true random source here.
  link_crypto::random(pr.priv, sizeof pr.priv);
  if (!link_crypto::publicKey(pr.priv, pr.pub) || !commitOf(pr.pub, pr.commit) || !addPeer(kBroadcast, nullptr)) {
    pairFail("crypto");
    return false;
  }
  pr.role = role;
  pr.t0 = millis();
  pr.lastHello = pr.t0 - kPairHelloMs;
  err = "";
  st = PAIRING;
  return true;
}

bool confirmPairing() {
  if (st != PAIR_CONFIRM) return false;
  const bool ok = pr.role == ROLE_RECEIVER
                      ? link_store::keepReceiverPmk(pr.pmk) && link_store::addNode(pr.peerMac, pr.lmk)
                      : link_store::saveNode(pr.peerMac, pr.pmk, pr.lmk);
  wipePair();
  radioDown();
  if (!ok) {
    err = "nvs";
    st = FAILED;
    return false;
  }
  st = PAIRED;
  return true;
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
  if (st == PAIRING || st == PAIR_CONFIRM) wipePair();
  wlN = 0;
  radioDown();
  link_crypto::wipe(wl, sizeof wl);
  link_crypto::wipe(nodeLmk, sizeof nodeLmk);
  st = OFF;
}

void loop(uint32_t now) {
  if (st == PAIRING || st == PAIR_CONFIRM) {
    pairLoop(now);
    return;
  }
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
  v.role = (st == PAIRING || st == PAIR_CONFIRM) ? pr.role : ROLE_NONE;
  v.channel = st == OFF || st == NOT_PAIRED ? 0 : kChannel;
  v.dbm = dbmSet;
  v.nodes = wlN;
  v.sent = sent;
  v.sendErr = sendErr;
  v.code = st == PAIR_CONFIRM ? pr.code : 0;
  if (st == PAIRING || st == PAIR_CONFIRM) {
    const uint32_t age = millis() - pr.t0;
    v.pairLeftS = age >= kPairWindowMs ? 0 : (uint8_t)((kPairWindowMs - age + 999) / 1000);
  }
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

bool wipeKeys() {
  stop();
  return link_store::wipe();
}
}
