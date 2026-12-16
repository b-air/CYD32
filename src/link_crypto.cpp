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
#include <mbedtls/ecdh.h>
#include <mbedtls/ecp.h>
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
static void clamp(uint8_t k[32]) {
  k[0] &= 248;
  k[31] &= 127;
  k[31] |= 64;
}
static bool allZero(const uint8_t *p, size_t n) {
  uint8_t o = 0;
  for (size_t i = 0; i < n; i++) o |= p[i];
  return o == 0;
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
static bool importX25519(const uint8_t priv[32], psa_key_id_t &id) {
  psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_MONTGOMERY));
  psa_set_key_bits(&a, 255);
  psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE);
  psa_set_key_algorithm(&a, PSA_ALG_ECDH);
  return psa_import_key(&a, priv, 32, &id) == PSA_SUCCESS;
}
bool publicKey(uint8_t priv[32], uint8_t pub[32]) {
  if (!psaReady()) return false;
  clamp(priv);
  psa_key_id_t id = 0;
  if (!importX25519(priv, id)) return false;
  size_t len = 0;
  const bool ok = psa_export_public_key(id, pub, 32, &len) == PSA_SUCCESS && len == 32;
  psa_destroy_key(id);
  return ok;
}
bool shared(const uint8_t priv[32], const uint8_t peerPub[32], uint8_t out[32]) {
  if (!psaReady()) return false;
  psa_key_id_t id = 0;
  if (!importX25519(priv, id)) return false;
  size_t len = 0;
  const bool ok = psa_raw_key_agreement(PSA_ALG_ECDH, id, peerPub, 32, out, 32, &len) == PSA_SUCCESS && len == 32;
  psa_destroy_key(id);
  return ok && !allZero(out, 32);
}
#else
static int rng(void *, unsigned char *buf, size_t n) {
  esp_fill_random(buf, n);
  return 0;
}
bool hmac(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32]) {
  const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  return md && mbedtls_md_hmac(md, key, keyLen, msg, msgLen, out) == 0;
}
bool publicKey(uint8_t priv[32], uint8_t pub[32]) {
  clamp(priv);
  mbedtls_ecp_group g;
  mbedtls_mpi d;
  mbedtls_ecp_point q;
  mbedtls_ecp_group_init(&g);
  mbedtls_mpi_init(&d);
  mbedtls_ecp_point_init(&q);
  size_t len = 0;
  bool ok = mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_CURVE25519) == 0 && mbedtls_mpi_read_binary_le(&d, priv, 32) == 0 &&
            mbedtls_ecp_mul(&g, &q, &d, &g.G, rng, nullptr) == 0 &&
            mbedtls_ecp_point_write_binary(&g, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &len, pub, 32) == 0 && len == 32;
  mbedtls_ecp_point_free(&q);
  mbedtls_mpi_free(&d);
  mbedtls_ecp_group_free(&g);
  return ok;
}
bool shared(const uint8_t priv[32], const uint8_t peerPub[32], uint8_t out[32]) {
  uint8_t k[32];
  memcpy(k, priv, 32);
  clamp(k);
  mbedtls_ecp_group g;
  mbedtls_mpi d, z;
  mbedtls_ecp_point q;
  mbedtls_ecp_group_init(&g);
  mbedtls_mpi_init(&d);
  mbedtls_mpi_init(&z);
  mbedtls_ecp_point_init(&q);
  bool ok = mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_CURVE25519) == 0 && mbedtls_mpi_read_binary_le(&d, k, 32) == 0 &&
            mbedtls_ecp_point_read_binary(&g, &q, peerPub, 32) == 0 &&
            mbedtls_ecdh_compute_shared(&g, &z, &q, &d, rng, nullptr) == 0 && mbedtls_mpi_write_binary_le(&z, out, 32) == 0;
  mbedtls_ecp_point_free(&q);
  mbedtls_mpi_free(&z);
  mbedtls_mpi_free(&d);
  mbedtls_ecp_group_free(&g);
  wipe(k, sizeof k);
  return ok && !allZero(out, 32);
}
#endif
}
