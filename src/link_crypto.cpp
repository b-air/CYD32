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
bool selfTest() {
  static const uint8_t kAPriv[32] = {
      0x77, 0x07, 0x6d, 0x0a, 0x73, 0x18, 0xa5, 0x7d, 0x3c, 0x16, 0xc1, 0x72, 0x51, 0xb2, 0x66, 0x45,
      0xdf, 0x4c, 0x2f, 0x87, 0xeb, 0xc0, 0x99, 0x2a, 0xb1, 0x77, 0xfb, 0xa5, 0x1d, 0xb9, 0x2c, 0x2a};
  static const uint8_t kAPub[32] = {
      0x85, 0x20, 0xf0, 0x09, 0x89, 0x30, 0xa7, 0x54, 0x74, 0x8b, 0x7d, 0xdc, 0xb4, 0x3e, 0xf7, 0x5a,
      0x0d, 0xbf, 0x3a, 0x0d, 0x26, 0x38, 0x1a, 0xf4, 0xeb, 0xa4, 0xa9, 0x8e, 0xaa, 0x9b, 0x4e, 0x6a};
  static const uint8_t kBPriv[32] = {
      0x5d, 0xab, 0x08, 0x7e, 0x62, 0x4a, 0x8a, 0x4b, 0x79, 0xe1, 0x7f, 0x8b, 0x83, 0x80, 0x0e, 0xe6,
      0x6f, 0x3b, 0xb1, 0x29, 0x26, 0x18, 0xb6, 0xfd, 0x1c, 0x2f, 0x8b, 0x27, 0xff, 0x88, 0xe0, 0xeb};
  static const uint8_t kBPub[32] = {
      0xde, 0x9e, 0xdb, 0x7d, 0x7b, 0x7d, 0xc1, 0xb4, 0xd3, 0x5b, 0x61, 0xc2, 0xec, 0xe4, 0x35, 0x37,
      0x3f, 0x83, 0x43, 0xc8, 0x5b, 0x78, 0x67, 0x4d, 0xad, 0xfc, 0x7e, 0x14, 0x6f, 0x88, 0x2b, 0x4f};
  static const uint8_t kShared[32] = {
      0x4a, 0x5d, 0x9d, 0x5b, 0xa4, 0xce, 0x2d, 0xe1, 0x72, 0x8e, 0x3b, 0xf4, 0x80, 0x35, 0x0f, 0x25,
      0xe0, 0x7e, 0x21, 0xc9, 0x47, 0xd1, 0x9e, 0x33, 0x76, 0xf0, 0x9b, 0x3c, 0x1e, 0x16, 0x17, 0x42};
  static const uint8_t kHmac[32] = {
      0xb0, 0x34, 0x4c, 0x61, 0xd8, 0xdb, 0x38, 0x53, 0x5c, 0xa8, 0xaf, 0xce, 0xaf, 0x0b, 0xf1, 0x2b,
      0x88, 0x1d, 0xc2, 0x00, 0xc9, 0x83, 0x3d, 0xa7, 0x26, 0xe9, 0x37, 0x6c, 0x2e, 0x32, 0xcf, 0xf7};
  uint8_t k[32], o[32];
  memcpy(k, kAPriv, 32);
  bool ok = publicKey(k, o) && equal(o, kAPub, 32);
  memcpy(k, kBPriv, 32);
  ok = ok && publicKey(k, o) && equal(o, kBPub, 32);
  ok = ok && shared(kAPriv, kBPub, o) && equal(o, kShared, 32);
  ok = ok && shared(kBPriv, kAPub, o) && equal(o, kShared, 32);
  uint8_t key[20];
  memset(key, 0x0b, sizeof key);
  static const uint8_t msg[] = {'H', 'i', ' ', 'T', 'h', 'e', 'r', 'e'};
  ok = ok && hmac(key, sizeof key, msg, sizeof msg, o) && equal(o, kHmac, 32);
  wipe(k, sizeof k);
  wipe(o, sizeof o);
  return ok;
}
}
