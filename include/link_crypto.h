// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Crypto for the node link: hardware RNG, HMAC-SHA256 and X25519.
// mbedtls 2.x (Arduino-ESP32 2.0.x) or PSA Crypto (Arduino-ESP32 3.x+, C5).
#pragma once
#include <stddef.h>
#include <stdint.h>
namespace link_crypto {
// esp_fill_random(). Callers start Wi-Fi first: with the RF on, the ESP32
// RNG is a true random source.
void random(uint8_t *buf, size_t n);
bool hmac(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32]);
// Constant-time compare and a wipe the compiler cannot drop.
bool equal(const uint8_t *a, const uint8_t *b, size_t n);
void wipe(void *p, size_t n);
// X25519. priv is 32 random bytes (clamped here); pub and shared are 32 bytes,
// little-endian (RFC 7748). shared() fails on an all-zero result.
bool publicKey(uint8_t priv[32], uint8_t pub[32]);
bool shared(const uint8_t priv[32], const uint8_t peerPub[32], uint8_t out[32]);
// Known-answer test of this build's crypto path (mbedtls 2.x or PSA): the
// RFC 7748 section 6.1 X25519 vectors (both public keys, shared secret both
// ways) and RFC 4231 test case 1 (HMAC-SHA256). Run before every pairing.
bool selfTest();
}
