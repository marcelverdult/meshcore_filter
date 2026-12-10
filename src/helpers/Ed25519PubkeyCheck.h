#pragma once

#include <stdint.h>

// Pre-checks before data reaches the CC310 Ed25519 verifier (mesh::Identity::verify, see Identity.cpp):
// the CC310 library keeps its mutex locked after a verify with the all zero key, so the next verify of any packet
// spins forever in SaSi_PalMutexLock. Inputs that no valid signature can have are rejected before the library sees them.
// Returns false for: a non canonical y (y >= 2^255-19), a point that does not decode, and a point of small
// order (8*P is the neutral element; this includes the all zero key and y=0, y=1, y=-1).
// Public data only: variable time is fine.
bool ed25519_pubkey_acceptable(const uint8_t pub[32]);

// S of a signature (bytes 32..63, little endian) must be below the group order L (RFC 8032, 5.1.7).
bool ed25519_sig_s_canonical(const uint8_t sig[64]);
