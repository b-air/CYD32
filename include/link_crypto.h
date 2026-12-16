// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Crypto for the node link: hardware RNG and HMAC-SHA256.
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
}
