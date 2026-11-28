#pragma once

#include <stdint.h>
#include <string.h>
#include <MeshCore.h>
#include <SHA256.h>

#include "ChannelFilter.h"

// The MAC the channel filter checks, in software (rweather SHA256): the first 2 bytes of the HMAC-SHA256 of the
// ciphertext with the 16 byte channel key padded with zeros to 32 bytes, as Utils::MACThenDecrypt computes the MAC of a
// channel packet. One header for the repeater and for the host test with the real library, so that the test runs the
// code the product runs.
inline void chfilterMacSoft(const uint8_t* key16, const uint8_t* cipher, size_t len, uint8_t out[2]) {
  uint8_t key[PUB_KEY_SIZE] = {};
  memcpy(key, key16, CHF_KEY_SIZE);
  SHA256 sha;
  sha.resetHMAC(key, PUB_KEY_SIZE);
  sha.update(cipher, len);
  sha.finalizeHMAC(key, PUB_KEY_SIZE, out, 2);
}
