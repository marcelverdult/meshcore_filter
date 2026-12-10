#include "Ed25519PubkeyCheck.h"
#include <string.h>

extern "C" {
#include "fe.h"
#include "ge.h"
}

bool ed25519_pubkey_acceptable(const uint8_t pub[32]) {
  // canonical y: the 255 bit value (sign bit masked) must be < p = 2^255-19.
  // p little endian: ed ff .. ff 7f. y >= p only if bytes 1..30 are all ff, byte 31 (masked) is 7f and byte 0 >= ed.
  bool high_all_ones = (pub[31] & 0x7f) == 0x7f;
  for (int i = 1; i < 31 && high_all_ones; i++) {
    if (pub[i] != 0xff) high_all_ones = false;
  }
  if (high_all_ones && pub[0] >= 0xed) return false;

  ge_p3 p;
  if (ge_frombytes_negate_vartime(&p, pub) != 0) return false;   // not on the curve

  // small order: 8*P == neutral element (X == 0 and Y == Z)
  ge_p1p1 t;
  ge_p3 q = p;
  for (int i = 0; i < 3; i++) {
    ge_p3_dbl(&t, &q);
    ge_p1p1_to_p3(&q, &t);
  }
  fe d;
  fe_sub(d, q.Y, q.Z);
  bool neutral = !fe_isnonzero(q.X) && !fe_isnonzero(d);
  return !neutral;
}

bool ed25519_sig_s_canonical(const uint8_t sig[64]) {
  // L = 2^252 + 27742317777372353535851937790883648493, little endian
  static const uint8_t L[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};
  const uint8_t* s = &sig[32];
  for (int i = 31; i >= 0; i--) {
    if (s[i] < L[i]) return true;
    if (s[i] > L[i]) return false;
  }
  return false;   // S == L
}
