// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "ota_portal.h"
#include <Arduino.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <mbedtls/sha256.h>
#include <string.h>
#include "cyd32_build_gen.h"
#include "fw_version.h"
#include "ota_wifi.h"

namespace {
constexpr uint32_t kMinImage = 64 * 1024;       // smaller files cannot be a CYD32 build
constexpr uint32_t kMultipartSlack = 4096;      // multipart framing around the file
constexpr uint32_t kConfirmMs = 120000;         // downgrade prompt
const char *kHdrToken = "X-CYD32-Token";
const char *kHdrSha = "X-CYD32-SHA256";

ota_portal::State st;
WebServer *server = nullptr;
uint32_t startedAt = 0, finishedAt = 0, confirmStart = 0;
esp_ota_handle_t handle = 0;
const esp_partition_t *target = nullptr;
bool otaOpen = false, failed = false;
mbedtls_sha256_context sha;
bool shaOpen = false;
uint8_t expectedSha[32];
const char *closeWhy = nullptr;  // set by request handlers, applied by loop()

// Result of the current POST /update, reset after each reply.
bool reqStarted = false;        // first file part seen (later parts are ignored)
bool uploadAuthorized = false;  // this request passed every gate and owns the OTA slot
int reqCode = 400;
const char *reqMsg = "expected one multipart file field";

void wipe(void *p, size_t n) {
  volatile uint8_t *v = static_cast<volatile uint8_t *>(p);
  while (n--) *v++ = 0;
}
void setMsg(const char *m) { strncpy(st.msg, m, sizeof st.msg - 1); st.msg[sizeof st.msg - 1] = 0; }

// Token alphabet without look-alike characters (no 0/O, 1/I/L).
constexpr char kAlphabet[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
static_assert(sizeof kAlphabet - 1 == 31, "token alphabet");
void newToken() {
  // esp_random() is the hardware RNG; the radio is on here, so it is a true
  // random source. Rejection sampling keeps every character uniform.
  for (uint8_t i = 0; i < ota_portal::kTokenLen;) {
    const uint8_t r = (uint8_t)(esp_random() & 0x1F);
    if (r < sizeof kAlphabet - 1) st.token[i++] = kAlphabet[r];
  }
  st.token[ota_portal::kTokenLen] = 0;
}
// Constant time with respect to the token contents; the length is public.
bool tokenOk(const String &got) {
  const size_t n = ota_portal::kTokenLen, gl = got.length();
  uint8_t d = (gl == n && st.token[0]) ? 0 : 1;
  for (size_t i = 0; i < n; i++) d |= (uint8_t)(i < gl ? got[i] : 0) ^ (uint8_t)st.token[i];
  return d == 0;
}
bool ctEqual32(const uint8_t *a, const uint8_t *b) {
  uint8_t d = 0;
  for (int i = 0; i < 32; i++) d |= a[i] ^ b[i];
  return d == 0;
}
int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
bool parseSha(const String &s, uint8_t out[32]) {
  if (s.length() != 64) return false;
  for (int i = 0; i < 32; i++) {
    const int h = hexVal(s[2 * i]), l = hexVal(s[2 * i + 1]);
    if (h < 0 || l < 0) return false;
    out[i] = (uint8_t)(h << 4 | l);
  }
  return true;
}

// LAN only (defence in depth on top of joining a private network): the peer
// must be RFC 1918 or link-local AND on the device's own subnet.
bool privateAddr(const IPAddress &a) {
  return a[0] == 10 || (a[0] == 172 && (a[1] & 0xF0) == 16) || (a[0] == 192 && a[1] == 168) ||
         (a[0] == 169 && a[1] == 254);
}
bool lanPeer() {
  const IPAddress peer = server->client().remoteIP(), me = WiFi.localIP(), mask = WiFi.subnetMask();
  if (!privateAddr(peer) || !privateAddr(me)) return false;
  for (int i = 0; i < 4; i++)
    if ((peer[i] & mask[i]) != (me[i] & mask[i])) return false;
  return true;
}
// DNS-rebinding defence: only the literal device address is accepted as Host.
bool hostOk() {
  const String h = server->hostHeader();
  return st.ip[0] && (h == st.ip || h == String(st.ip) + ":80");
}
bool gate() { return lanPeer() && hostOk(); }
void reply(int code, const String &body) {
  server->sendHeader("Cache-Control", "no-store");
  server->sendHeader("X-Content-Type-Options", "nosniff");
  server->send(code, "text/plain; charset=utf-8", body + "\n");
}

void closeShaCtx() {
  if (shaOpen) { mbedtls_sha256_free(&sha); shaOpen = false; }
}
void eraseWritten() {
  if (otaOpen) { esp_ota_abort(handle); otaOpen = false; }
  if (!target) return;
  const uint32_t sec = 4096;
  uint32_t n = (st.received + sec - 1) / sec * sec;
  if (n > target->size) n = target->size;
  if (n) esp_partition_erase_range(target, 0, n);  // never leave a partial image behind
}
void fail(const char *why) {
  if (failed) return;
  failed = true;
  setMsg(why);
  closeShaCtx();
  eraseWritten();
  st.phase = ota_portal::FAILED;
  finishedAt = millis();
}
void closeSession(const char *why) {
  wipe(st.token, sizeof st.token);
  closeShaCtx();
  if (otaOpen) { esp_ota_abort(handle); otaOpen = false; }
  if (server) server->stop();
  WiFi.disconnect(true);  // leave the network and switch the station off
  st.phase = ota_portal::CLOSED;
  setMsg(why);
  finishedAt = millis();
}
// Shared read window for marker scans (not used concurrently).
uint8_t scanBuf[1024 + 64];
// Bytes written to the OTA slot (the whole received image).
size_t writtenLen() { return st.received < target->size ? st.received : target->size; }
// Searches the freshly written slot for the fw_version marker.
bool findMarker(fw_version::Marker &out) {
  const size_t ml = sizeof(fw_version::Marker);
  const size_t len = writtenLen();
  for (size_t off = 0; off < len; off += 1024) {
    const size_t n = (off + sizeof scanBuf <= target->size) ? sizeof scanBuf : target->size - off;
    if (esp_partition_read(target, off, scanBuf, n) != ESP_OK) return false;
    for (size_t i = 0; i + ml <= n; i++)
      if (scanBuf[i] == 'C' && memcmp(scanBuf + i, fw_version::kMagic, 16) == 0) { memcpy(&out, scanBuf + i, ml); return true; }
  }
  return false;
}
// The target marker is part of the image (CYD32-TARGET:<env>).
bool findTarget(char *out, size_t cap) {
  if (!target || !out || cap < 2) return false;
  const char *pfx = fw_version::kTargetPrefix;
  const size_t pl = sizeof(fw_version::kTargetPrefix) - 1;  // 14, excludes NUL
  const size_t win = 1024 + pl + 32;
  const size_t len = writtenLen();
  out[0] = 0;
  for (size_t off = 0; off < len; off += 1024) {
    const size_t want = (off + win <= target->size) ? win : target->size - off;
    const size_t n = want < sizeof scanBuf ? want : sizeof scanBuf;
    if (n < pl) break;
    if (esp_partition_read(target, off, scanBuf, n) != ESP_OK) return false;
    for (size_t i = 0; i + pl < n; i++) {
      if (scanBuf[i] != 'C' || memcmp(scanBuf + i, pfx, pl) != 0) continue;
      size_t k = 0;
      const uint8_t *s = scanBuf + i + pl;
      const size_t maxn = n - (i + pl);
      while (k < maxn && k + 1 < cap) {
        const char c = (char)s[k];
        if (c == 0) {
          if (k > 0) { out[k] = 0; return true; }
          break;  // prefix-only (the search needle itself); keep scanning
        }
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) break;
        out[k++] = c;
      }
    }
  }
  return false;
}
void activate() {
  // SHA-256 matched, ESP-IDF validated the image, board and version accepted:
  // only now switch the boot slot (esp_ota_set_boot_partition verifies it again).
  if (esp_ota_set_boot_partition(target) != ESP_OK) { failed = false; fail("set_boot_partition failed"); return; }
  wipe(st.token, sizeof st.token);  // the session ends with this update
  st.phase = ota_portal::SUCCESS;
  setMsg("installed, rebooting");
  finishedAt = millis();
}
void reject(int code, const char *msg) { reqCode = code; reqMsg = msg; }
void handleUploadChunk() {
  HTTPUpload &up = server->upload();
  if (up.status == UPLOAD_FILE_START) {
    if (reqStarted) { uploadAuthorized = false; return; }  // one file per request
    reqStarted = true;
    uploadAuthorized = false;
    if (!gate()) { reject(403, "forbidden"); return; }
    if (st.phase != ota_portal::WAITING) { reject(503, "busy"); return; }
    if (!tokenOk(server->header(kHdrToken))) {
      st.badTokens++;
      snprintf(st.msg, sizeof st.msg, "wrong token (%u/%u)", (unsigned)st.badTokens, (unsigned)ota_portal::kMaxBadTokens);
      reject(403, "wrong token");
      if (st.badTokens >= ota_portal::kMaxBadTokens) closeWhy = "too many wrong tokens";
      return;
    }
    if (!parseSha(server->header(kHdrSha), expectedSha)) { reject(400, "missing or invalid " "X-CYD32-SHA256 (64 hex digits)"); return; }
    target = esp_ota_get_next_update_partition(nullptr);
    if (!target) { reject(500, "no OTA partition"); return; }
    st.expected = server->clientContentLength();
    if (st.expected > target->size + kMultipartSlack) { target = nullptr; reject(413, "file larger than the OTA slot"); return; }
    failed = false;
    st.received = 0;
    // Sequential writes: each flash sector is erased right before it is written.
    if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) { target = nullptr; reject(500, "esp_ota_begin failed"); return; }
    otaOpen = true;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts_ret(&sha, 0);
    shaOpen = true;
    uploadAuthorized = true;
    st.phase = ota_portal::RECEIVING;
    setMsg("receiving...");
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!uploadAuthorized || failed) return;
    if (st.received == 0 && up.currentSize > 0 && up.buf[0] != 0xE9) { fail("not an ESP32 image"); return; }
    if (st.received + up.currentSize > target->size) { fail("file larger than the OTA slot"); return; }
    mbedtls_sha256_update_ret(&sha, up.buf, up.currentSize);
    if (esp_ota_write(handle, up.buf, up.currentSize) != ESP_OK) { fail("flash write error"); return; }
    st.received += up.currentSize;
  } else if (up.status == UPLOAD_FILE_END) {
    if (!uploadAuthorized || failed) return;
    st.phase = ota_portal::VERIFYING;
    if (st.received < kMinImage) { fail("file too small"); return; }
    // 1. SHA-256 of the received bytes against the uploader's value.
    uint8_t got[32];
    mbedtls_sha256_finish_ret(&sha, got);
    closeShaCtx();
    if (!ctEqual32(got, expectedSha)) { fail("SHA-256 mismatch"); return; }
    // 2. Image structure, segment checksums and appended hash (esp_image_verify).
    const esp_err_t e = esp_ota_end(handle);
    otaOpen = false;
    if (e != ESP_OK) { fail("invalid image (esp_ota_end)"); return; }
    // 3. Reject a binary built for another board.
    char imgTarget[33] = {0};
    if (!findTarget(imgTarget, sizeof imgTarget)) { fail("wrong board (no target marker)"); return; }
    if (strcmp(imgTarget, CYD32_TARGET) != 0) {
      char why[64];
      snprintf(why, sizeof why, "wrong board (image is for %.20s)", imgTarget);
      fail(why);
      return;
    }
    // 4. Anti-downgrade: an older (or unversioned) image needs a confirmation on the device.
    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(target, &desc) != ESP_OK) { fail("no app descriptor"); return; }
    fw_version::Marker nv;
    const bool found = findMarker(nv);
    if (!found || fw_version::compare(nv, fw_version::running) < 0) {
      snprintf(st.msg, sizeof st.msg, found ? "DOWNGRADE to %u.%u.%u: confirm on screen" : "DOWNGRADE (unknown version): confirm on screen",
               nv.major, nv.minor, nv.patch);
      st.phase = ota_portal::AWAIT_CONFIRM;
      confirmStart = millis();
      return;
    }
    activate();
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    if (!uploadAuthorized) return;
    fail("transfer aborted");
  }
}
void handleUploadDone() {
  if (uploadAuthorized) {
    const bool ok = st.phase == ota_portal::SUCCESS, ask = st.phase == ota_portal::AWAIT_CONFIRM;
    reply(ok ? 200 : ask ? 202 : 400, st.msg);
  } else {
    reply(reqCode, reqMsg);
  }
  reqStarted = uploadAuthorized = false;
  reqCode = 400;
  reqMsg = "expected one multipart file field";
}
void handleRoot() {
  if (!gate()) { reply(403, "forbidden"); return; }
  String t = "CYD32 LAN update session (unsigned, LAN only)\nVersion " CYD32_VERSION "\nCommit " CYD32_COMMIT
             "\nTarget " CYD32_TARGET "\nLicence " CYD32_LICENSE "\nSource " CYD32_SOURCE_URL
             "\nUpload: POST /update, multipart field \"fw\", headers X-CYD32-Token and X-CYD32-SHA256";
  // Reference running_target so --gc-sections keeps CYD32-TARGET:<env> in the image.
  t += "\nMarker ";
  t += fw_version::running_target + sizeof(fw_version::kTargetPrefix) - 1;
  reply(200, t);
}
void beginServer() {
  server = new WebServer(80);
  static const char *hdrs[] = {kHdrToken, kHdrSha};
  server->collectHeaders(hdrs, 2);
  server->on("/", HTTP_GET, handleRoot);
  server->on("/update", HTTP_POST, handleUploadDone, handleUploadChunk);
  server->onNotFound([] { reply(404, "not found"); });
  server->begin();
}
}  // namespace

namespace ota_portal {
void confirmDowngrade(bool yes) {
  if (st.phase != AWAIT_CONFIRM) return;
  if (yes) activate();
  else { failed = false; fail("downgrade cancelled"); }
}
void start() {
  memset(&st, 0, sizeof st);
  closeWhy = nullptr;
  startedAt = millis();
  st.phase = CONNECTING;
  char pass[ota_wifi::kPassMax + 1];
  if (!ota_wifi::load(st.ssid, pass)) { wipe(pass, sizeof pass); closeSession("no Wi-Fi network set"); return; }
  WiFi.persistent(false);   // nothing written to the Wi-Fi driver's NVS
  WiFi.mode(WIFI_STA);      // station only: never an access point
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(st.ssid, pass);
  wipe(pass, sizeof pass);
  newToken();
  setMsg("joining Wi-Fi...");
}
void cancel() {
  if (st.phase == CONNECTING || st.phase == WAITING || st.phase == FAILED) closeWhy = "cancelled on the device";
}
void loop() {
  if (st.phase == IDLE) return;
  const uint32_t now = millis();
  if (st.phase == CLOSED || st.phase == SUCCESS) {
    // Reboot into the normal receive-only mode (or into the new firmware).
    if (now - finishedAt > (st.phase == SUCCESS ? 2500u : 1500u)) ESP.restart();
    return;
  }
  if (closeWhy) { closeSession(closeWhy); closeWhy = nullptr; return; }
  const bool up = WiFi.status() == WL_CONNECTED;
  if (st.phase == CONNECTING && up) {
    strncpy(st.ip, WiFi.localIP().toString().c_str(), sizeof st.ip - 1);
    if (!server) beginServer();
    st.phase = WAITING;
    setMsg("waiting for upload");
  } else if (st.phase == WAITING && !up) {
    st.ip[0] = 0;
    st.phase = CONNECTING;
    setMsg("joining Wi-Fi...");
  }
  if (server) server->handleClient();
  const uint32_t el = now - startedAt;
  st.remainingS = el >= kSessionMs ? 0 : (kSessionMs - el) / 1000;
  if (st.phase == FAILED && now - finishedAt > 1000) { st.phase = up ? WAITING : CONNECTING; failed = false; target = nullptr; }
  if (st.phase == AWAIT_CONFIRM && now - confirmStart > kConfirmMs) { failed = false; fail("downgrade not confirmed"); }
  if (el >= kSessionMs && (st.phase == CONNECTING || st.phase == WAITING)) closeSession("session timed out");
  // Hard cap (a pending downgrade prompt or a stalled transfer cannot keep it open).
  else if (el >= kSessionMs + kConfirmMs + 10000) closeSession("session timed out");
}
const State &state() { return st; }
}  // namespace ota_portal
