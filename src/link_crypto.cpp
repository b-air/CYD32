// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
#include "link_crypto.h"
#include <esp_random.h>
#include <string.h>
#if __has_include(<psa/crypto.h>) && __has_include(<mbedtls/build_info.h>)
#include <mbedtls/build_info.h>
#endif
#include <mbedtls/version.h>
#if MBEDTLS_VERSION_MAJOR >= 4
#define CYD32_LINK_PSA 1
#include <psa/crypto.h>
#else
#define CYD32_LINK_PSA 0
#include <mbedtls/md.h>
#endif

namespace link_crypto {
void random(uint8_t *buf, size_t n) { esp_fill_random(buf, n); }
void wipe(void *p, size_t n) {
  volatile uint8_t *v = static_cast<volatile uint8_t *>(p);
  while (n--) *v++ = 0;
}
bool equal(const uint8_t *a, const uint8_t *b, size_t n) {
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
  return d == 0;
}
#if CYD32_LINK_PSA
static bool psaReady() {
  static bool ok = false;
  if (!ok) ok = psa_crypto_init() == PSA_SUCCESS;
  return ok;
}
bool hmac(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32]) {
  if (!psaReady()) return false;
  psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&a, PSA_KEY_TYPE_HMAC);
  psa_set_key_bits(&a, keyLen * 8);
  psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
  psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_256));
  psa_key_id_t id = 0;
  if (psa_import_key(&a, key, keyLen, &id) != PSA_SUCCESS) return false;
  size_t len = 0;
  const bool ok = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), msg, msgLen, out, 32, &len) == PSA_SUCCESS && len == 32;
  psa_destroy_key(id);
  return ok;
}
#else
bool hmac(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32]) {
  const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  return md && mbedtls_md_hmac(md, key, keyLen, msg, msgLen, out) == 0;
}
#endif
}
